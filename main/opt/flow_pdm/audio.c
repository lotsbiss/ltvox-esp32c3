#include "audio.h"

#include <stdbool.h>
#include <string.h>
#include "driver/i2s_pdm.h"
#include "esp_attr.h"
#include "esp_memory_utils.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "../../tri_uart.h"

#if !CONFIG_IDF_TARGET_ESP32S3 || !CONFIG_ESP_MAIN_TASK_AFFINITY_CPU0
#error "Keep I2S allocation, PCM producer and refill task on CPU0"
#endif

// The public streaming ABI is shared with PWM. For PDM, played counts
// real samples at DMA completion. elapsed_us includes the last padded
// descriptor and two silent descriptors (one 200-point synthesis hop).
_Static_assert(SAMPLE_HZ == 16000 && AUDIO_GPIO == 10, "unexpected PCM rate or GPIO");

enum {
    // Split each 200-point synthesis hop across two DMA descriptors.
    // A third descriptor leaves two full slots between refill and reuse.
    BLOCK_SAMPLES = 100, DESCRIPTORS = 3, DRAIN_BLOCKS = 2,
    RAMP = SAMPLE_HZ / 200, STALL_US = 250000,
    PREFILL_MIN = BLOCK_SAMPLES * DESCRIPTORS + RAMP,
    CAPACITY_MIN = PREFILL_MIN + BLOCK_SAMPLES,
};
_Static_assert(BLOCK_SAMPLES * DESCRIPTORS == PDM_DMA_SAMPLES, "PDM DMA capacity");
_Static_assert(DRAIN_BLOCKS * BLOCK_SAMPLES == 200, "keep one full hop for filter drain");
#define BARRIER() __asm__ volatile ("" ::: "memory")

static i2s_chan_handle_t tx;
static bool faulted;
// Keep I2S running once first used. PCM zero preserves the PDM midpoint
// through the RC filter; disabling TX at every EOF can step it to a rail.
static bool carrier_on;
// Separate from stream so we can reset the whole per-utterance state while
// idle DMA interrupts continue. The producer and ISR share CPU0.
static volatile bool feeding;
#if LTVOX_PSRAM_RING
// Only the task reads PSRAM. The IRAM callback drains this internal FIFO,
// including during temporary cache suspension. No external pointer is
// dereferenced by the ISR. Tag counters are absolute PCM sample indices.
enum { STAGE_SAMPLES = 16 * BLOCK_SAMPLES };
static int16_t stage[STAGE_SAMPLES];
static TaskHandle_t refiller;
#endif
static struct {
    const int16_t *pcm;
    uint32_t capacity;
    volatile uint32_t copied;
#if LTVOX_PSRAM_RING
    volatile uint32_t staged;
#endif
    uint32_t pos;
    volatile uint32_t published, played;
    volatile bool eos, done, bad_dma;
    uint16_t valid[DESCRIPTORS], missing[DESCRIPTORS];
    void *buffer[DESCRIPTORS];
    uint32_t slot, underrun, priming;
    volatile uint32_t min_queued;
    uint8_t drain_left;
    int64_t started_us, ended_us;
} stream;
static struct {
    int16_t *ring;
    uint32_t prefill, next;
    int64_t wait_us;
    bool open, started;
} producer;

#if LTVOX_PSRAM_RING
static void stage_pcm(void)
{
    const uint32_t start=stream.staged;
    uint32_t pos=start;
    const uint32_t room=STAGE_SAMPLES-(start-stream.copied);
    const uint32_t ready=stream.published-start;
    uint32_t remaining=ready<room?ready:room;
    while(remaining){
        const uint32_t from=pos%stream.capacity, to=pos%STAGE_SAMPLES;
        uint32_t n=stream.capacity-from;
        if(n>STAGE_SAMPLES-to)n=STAGE_SAMPLES-to;
        if(n>remaining)n=remaining;
        memcpy(stage+to,stream.pcm+from,n*sizeof(*stage));
        pos+=n;
        remaining-=n;
    }
    BARRIER();
    stream.staged=pos;
}

// Higher priority than the sole producer, pinned to the producer's core.
// It never blocks during a copy, so prepare/abort cannot race a refill.
static void refill_task(void *unused)
{
    (void)unused;
    for(;;){
        ulTaskNotifyTake(pdTRUE,portMAX_DELAY);
        if(feeding && !stream.done && !stream.bad_dma)stage_pcm();
    }
}
#endif

// Run in the producer only during preload, then exclusively in the DMA ISR.
// Retain the last 80 samples until EOS to match the PWM ramp.
static void IRAM_ATTR fill_block(int16_t *dst, unsigned slot)
{
    const bool eof = stream.eos;
    const uint32_t published = stream.published;
    const uint32_t copied = stream.copied;
    const uint32_t left = published - copied;
    const uint32_t available = eof ? left : (left > RAMP ? left - RAMP : 0);
    uint32_t n = available < BLOCK_SAMPLES ? available : BLOCK_SAMPLES;
    const uint32_t requested = n;
#if LTVOX_PSRAM_RING
    const uint32_t staged = stream.staged - copied;
    if (n > staged) n = staged;
#endif
    uint32_t pos = stream.pos;
    BARRIER();
    for (unsigned i = 0; i < n; ++i) {
#if LTVOX_PSRAM_RING
        int32_t x = stage[pos];
        if (++pos == STAGE_SAMPLES) pos = 0;
#else
        int32_t x = stream.pcm[pos];
        if (++pos == stream.capacity) pos = 0;
#endif
        const uint32_t first = copied + i, last = left - 1 - i;
        const uint32_t edge = first < last ? first : last;
        if (edge < RAMP) x = x * (int32_t)edge / RAMP;
        dst[i] = (int16_t)x;
    }
    for (unsigned i = n; i < BLOCK_SAMPLES; ++i) dst[i] = 0;
    stream.valid[slot] = n;
    stream.missing[slot] = eof ? requested - n : BLOCK_SAMPLES - n;
    BARRIER();
    stream.copied = copied + n;
    stream.pos = pos;
}

// IDF returns the just-completed descriptor. Never mix the callback refill
// scheme with i2s_channel_write(). No queue operation, allocation or log here.
static bool IRAM_ATTR on_sent(i2s_chan_handle_t handle, i2s_event_data_t *event, void *ctx)
{
    (void)handle;
    (void)ctx;
    // IDF zeros the returned descriptor *before* this callback. While idle
    // it stays silent. Do not touch stream, including the old PCM pointer.
    if (!feeding) return false;
    BARRIER();
    if (stream.done || stream.bad_dma) return false;
    unsigned slot = stream.slot;
#if LTVOX_PSRAM_RING
    BaseType_t wake = pdFALSE;
    if (stream.staged != stream.published) vTaskNotifyGiveFromISR(refiller, &wake);
#else
    const BaseType_t wake = pdFALSE;
#endif
    if (!event->dma_buf || event->size != BLOCK_SAMPLES * sizeof(int16_t) ||
        (stream.buffer[slot] && stream.buffer[slot] != event->dma_buf)) {
        stream.bad_dma = true;
        return wake == pdTRUE;
    }
    stream.buffer[slot] = event->dma_buf;
    const unsigned next = slot + 1 == DESCRIPTORS ? 0 : slot + 1;
    if (stream.priming) {
        // Warm start: only fill descriptors handed back by DMA. The first
        // three completions are old silence, not audio or an underrun.
        // DMA then starts consuming the first newly filled block.
        if (--stream.priming == 0) stream.started_us = esp_timer_get_time();
        fill_block((int16_t *)event->dma_buf, slot);
        stream.slot = next;
        return wake == pdTRUE;
    }
    if (stream.drain_left) {
        // All published PCM has crossed EOF. The driver clears DMA before
        // this callback; allow 200 more zero samples for FIFO/filter tails.
        stream.slot = next;
        if (--stream.drain_left == 0) {
            stream.ended_us = esp_timer_get_time();
            BARRIER();
            stream.done = true;
        }
        return wake == pdTRUE;
    }
    const uint32_t played = stream.played + stream.valid[slot];
    stream.underrun += stream.missing[slot];
    BARRIER();
    stream.played = played;
    const uint32_t remaining = stream.published - played;
    if (!stream.eos && remaining < stream.min_queued) stream.min_queued = remaining;
    if (stream.eos && !remaining) stream.drain_left = DRAIN_BLOCKS;
    else fill_block((int16_t *)event->dma_buf, slot);
    stream.slot = next;
    return wake == pdTRUE;
}

void audio_init(void)
{
    if (tx) return;
#if LTVOX_PSRAM_RING
    ESP_ERROR_CHECK(xTaskCreatePinnedToCore(refill_task, "pdm_refill", 3072, NULL,
                    configMAX_PRIORITIES-3, &refiller, 0)==pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
#endif
    i2s_chan_config_t config = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    config.dma_desc_num = DESCRIPTORS;
    config.dma_frame_num = BLOCK_SAMPLES;
    config.auto_clear_after_cb = false;
    config.auto_clear_before_cb = true;
    ESP_ERROR_CHECK(i2s_new_channel(&config, &tx, NULL));

    i2s_pdm_tx_config_t pdm = {
        .clk_cfg = I2S_PDM_TX_CLK_DAC_DEFAULT_CONFIG(SAMPLE_HZ),
        .slot_cfg = I2S_PDM_TX_SLOT_PCM_FMT_DAC_DEFAULT_CONFIG(
            I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .clk = I2S_GPIO_UNUSED, .dout = AUDIO_GPIO, .dout2 = I2S_GPIO_UNUSED,
        },
    };
    pdm.clk_cfg.clk_src = I2S_CLK_SRC_PLL_160M;
#if defined(LTVOX_PDM_EXACT) && LTVOX_PDM_EXACT
    // 160 MHz / (2 + 29/48) gives the 61.44 MHz master clock.
    enum { MCLK_HZ = 61440000 };
    pdm.clk_cfg.bclk_div = 10;
#else
    // IDF 6.1 on I2S HW v2 substitutes a low-noise integer divider.
    // Keep it: 160 MHz / 2 / 13 / 384 = 16025.641 Hz, 6240 us/block.
    pdm.clk_cfg.bclk_div = 13;
#endif
    ESP_ERROR_CHECK(i2s_channel_init_pdm_tx_mode(tx, &pdm));
#if defined(LTVOX_PDM_EXACT) && LTVOX_PDM_EXACT
    // Without this correction, divide-by-10 would run PDM at 8 MHz.
    const i2s_tuning_config_t restore = { .tune_mode = I2S_TUNING_MODE_RESET };
    i2s_tuning_info_t actual = {0};
    ESP_ERROR_CHECK(i2s_channel_tune_rate(tx, &restore, &actual));
    ESP_ERROR_CHECK(actual.curr_mclk_hz == MCLK_HZ ? ESP_OK : ESP_ERR_INVALID_STATE);
#endif
    const i2s_event_callbacks_t callbacks = { .on_sent = on_sent };
    ESP_ERROR_CHECK(i2s_channel_register_event_callback(tx, &callbacks, NULL));
}

static bool valid_buffer(const int16_t *data, uint32_t n)
{
    if (!data || ((uintptr_t)data&1) || !n || n>1024*1024) return false;
    const void *end=(const void *)((uintptr_t)data+2*n-1);
#if LTVOX_PSRAM_RING
    if (esp_ptr_external_ram(data) && esp_ptr_external_ram(end)) return true;
#endif
    return esp_ptr_in_dram(data) && esp_ptr_in_dram(end);
}

static void prepare(const int16_t *pcm, uint32_t capacity)
{
    memset(&stream, 0, sizeof(stream));
    memset(&producer, 0, sizeof(producer));
    stream.pcm = pcm;
    stream.capacity = capacity;
    stream.min_queued = UINT32_MAX;
    producer.open = true;
}

esp_err_t audio_stream_begin(int16_t *ring, uint32_t capacity, uint32_t prefill)
{
    if (!tx || producer.open || faulted) return ESP_ERR_INVALID_STATE;
    if (capacity < CAPACITY_MIN || prefill > capacity || !valid_buffer(ring, capacity))
        return ESP_ERR_INVALID_ARG;
    prepare(ring, capacity);
    producer.ring = ring;
    producer.prefill = prefill < PREFILL_MIN ? PREFILL_MIN : prefill;
    return ESP_OK;
}

int audio_stream_raise_prefill(uint32_t samples)
{
    if (!producer.open || producer.started || samples > stream.capacity ||
        samples <= producer.prefill) return 0;
    producer.prefill = samples;
    return 1;
}

static esp_err_t start_tx(void)
{
#if LTVOX_PSRAM_RING
    stage_pcm();
#endif
    if (carrier_on) {
        stream.priming = DESCRIPTORS;
        producer.started = true;
        BARRIER();
        feeding = true;
        return ESP_OK;
    }
    int16_t frame[BLOCK_SAMPLES];
    for (unsigned slot = 0; slot < DESCRIPTORS; ++slot) {
        fill_block(frame, slot);
        size_t loaded = 0;
        esp_err_t err = i2s_channel_preload_data(tx, frame, sizeof(frame), &loaded);
        if (err != ESP_OK || loaded != sizeof(frame)) {
            faulted = true; // A partial preload cannot be reused as a fresh stream.
            return err != ESP_OK ? err : ESP_ERR_INVALID_SIZE;
        }
    }
    stream.started_us = esp_timer_get_time();
    BARRIER();
    feeding = true;
    esp_err_t result = i2s_channel_enable(tx);
    if (result == ESP_OK) {
        carrier_on = producer.started = true;
    } else {
        feeding = false;
        faulted = true;
    }
    return result;
}

// A short utterance can start before the normal prefill while the UART
// still accepts new lines. Do not pad the three initial DMA slots with a
// false underrun. Shorter clips instead start after EOS in stream_end.
esp_err_t audio_stream_arm(void)
{
    if (!producer.open || stream.eos || faulted) return ESP_ERR_INVALID_STATE;
    if (producer.started) return ESP_OK;
    if (stream.published < PREFILL_MIN) return ESP_ERR_INVALID_SIZE;
    return start_tx();
}

uint32_t audio_stream_minimum(void)
{
    return stream.min_queued;
}

static esp_err_t close_stream(bool dma_failed)
{
    feeding = false;
    BARRIER();
    producer.open = producer.started = false;
    // Only reset the peripheral on a real fault. Normal EOS, an empty
    // stream and a producer abort all return to continuous zero PCM.
    if (carrier_on && (dma_failed || stream.bad_dma)) {
        esp_err_t result = i2s_channel_disable(tx);
        if (result == ESP_OK) carrier_on = false;
        else faulted = true;
        return result;
    }
    return ESP_OK;
}

void audio_stream_abort(void)
{
    if (producer.open) (void)close_stream(false);
}

uint32_t audio_stream_queued(void)
{
    return producer.open ? stream.published - stream.played : 0;
}

// Only PCM not yet copied by fill_block occupies the ring. Use actual
// copies, not a fixed DMA credit: warm priming and a short fill can leave
// fewer than three full descriptors. played remains the playback clock.
static inline uint32_t ring_free(void)
{
    return stream.capacity - (stream.published - stream.copied);
}

static esp_err_t wait_for_progress(bool draining)
{
    int64_t since = esp_timer_get_time(), last = since, now;
    uint32_t prior = stream.played;
    do {
        vTaskDelay(1);
        // Producer task only. Keep receiving control commands while the
        // ring is full or the final PCM is being drained.
        ch8_console_poll();
        if (stream.bad_dma) return ESP_FAIL;
        now = esp_timer_get_time();
        const uint32_t played = stream.played;
        if (played != prior) {
            prior = played;
            last = now;
        } else if (now - last >= STALL_US && !stream.done) {
            return ESP_ERR_TIMEOUT;
        }
    } while (draining ? !stream.done : ring_free() == 0);
    if (!draining) producer.wait_us += now - since;
    return ESP_OK;
}

esp_err_t audio_stream_push(const int16_t *samples, uint32_t count)
{
    if (!producer.open || stream.eos) return ESP_ERR_INVALID_STATE;
    if ((!samples && count) || count > UINT32_MAX - stream.published)
        return ESP_ERR_INVALID_ARG;
    while (count) {
        if (stream.bad_dma) {
            audio_stream_abort();
            return ESP_FAIL;
        }
        const uint32_t room = ring_free();
        if (!room) {
            if (!producer.started) return ESP_ERR_INVALID_STATE;
            esp_err_t err = wait_for_progress(false);
            if (err != ESP_OK) {
                (void)close_stream(true);
                return err;
            }
            continue;
        }
        const uint32_t n = count < room ? count : room;
        const uint32_t span = stream.capacity - producer.next;
        const uint32_t first = n < span ? n : span;
        BARRIER();
        int16_t *target = producer.ring + producer.next;
        if (samples != target) memcpy(target, samples, first * sizeof(*samples));
        if (n > first) memcpy(producer.ring, samples + first, (n - first) * sizeof(*samples));
        producer.next = n < span ? producer.next + n : n - span;
        BARRIER();
        stream.published += n;
        count -= n;
        samples += n;
        if (!producer.started && stream.published >= producer.prefill) {
            esp_err_t err = start_tx();
            if (err != ESP_OK) {
                audio_stream_abort();
                return err;
            }
        }
    }
    return ESP_OK;
}

esp_err_t audio_stream_end(audio_stream_stats_t *stats)
{
    if (!producer.open) return ESP_ERR_INVALID_STATE;
    BARRIER();
    stream.eos = true;
    esp_err_t result = ESP_OK;
    if (stream.published) {
        if (!producer.started) result = start_tx();
        if (result == ESP_OK && !stream.done) result = wait_for_progress(true);
    }
    esp_err_t stopped = close_stream(result != ESP_OK);
    if (stats) {
        *stats = (audio_stream_stats_t) {
            .underrun_samples = stream.underrun,
            .min_queued = stream.min_queued == UINT32_MAX ? stream.published : stream.min_queued,
            .played = stream.played,
            .started_us = stream.started_us,
            .elapsed_us = stream.done ? stream.ended_us - stream.started_us : 0,
            .wait_us = producer.wait_us,
        };
    }
    return result != ESP_OK ? result : stopped;
}

esp_err_t audio_play(const int16_t *pcm, uint32_t count)
{
    if (!tx || producer.open || faulted) return ESP_ERR_INVALID_STATE;
    if (!valid_buffer(pcm, count)) return ESP_ERR_INVALID_ARG;
    prepare(pcm, count);
    stream.published = count;
    return audio_stream_end(NULL);
}
