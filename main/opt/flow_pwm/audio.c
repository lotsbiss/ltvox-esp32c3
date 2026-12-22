#include "audio.h"
#include "../../tri_uart.h"

#include <stdbool.h>
#include <string.h>
#include "driver/gptimer.h"
#include "driver/ledc.h"
#include "esp_attr.h"
#include "esp_intr_alloc.h"
#include "esp_memory_utils.h"
#include "esp_private/gptimer.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal/timer_ll.h"
#include "soc/interrupts.h"
#include "soc/ledc_reg.h"
#include "soc/timer_group_reg.h"

#if !CONFIG_IDF_TARGET_ESP32C3 || !CONFIG_FREERTOS_UNICORE
#error "The PWM peripheral snapshot and single-core queue are ESP32-C3 specific"
#endif

enum { TIMER_HZ = 8000000, MID = 256, RAMP = SAMPLE_HZ / 200, STALL_US = 250000 };
_Static_assert(TIMER_HZ % SAMPLE_HZ == 0, "inexact sample period");
_Static_assert(TIMG_LL_GPTIMERS_PER_INST == 1, "expected one timer per group");

static gptimer_handle_t clock_timer;
static intr_handle_t interrupt;
static timg_dev_t *peripheral;


// Aligned 32-bit loads/stores are indivisible on this single core. Volatile
// counters have exactly one writer each. Compiler barriers publish PCM and
// release consumed slots. No spinlock, task notification or RTOS call per tick.
static struct {
    const int16_t *next;
    uint32_t limit;
    uint32_t alarm, ledc0, ledc1;
    const int16_t *pcm, *end;
    uint32_t capacity;
    volatile uint32_t published, played;
    volatile uint32_t eos;
    volatile bool done;
    uint32_t min_queued, missing;
    int64_t ended_us;
} stream;
static struct {
    int16_t *ring;
    uint32_t prefill, next;
    int64_t started_us, wait_us;
    bool open, started;
} producer;

#define BARRIER() __asm__ volatile ("" ::: "memory")

#if CH8_C3_FAST_PWM_IRQ
#include "pwm_dispatch.inc"
#endif

// Exclusive channel 0. Preserve the configuration latched by ledc_channel_config.
// The sequence matches ledc_ll_set_duty_int_part / set_duty_start / ls_channel_update.
static inline __attribute__((always_inline)) void write_pwm(uint32_t duty)
{
    REG_WRITE(LEDC_LSCH0_DUTY_REG, duty << 4);
    REG_WRITE(LEDC_LSCH0_CONF1_REG, stream.ledc1);
    REG_WRITE(LEDC_LSCH0_CONF0_REG, stream.ledc0);
}

static void IRAM_ATTR sample_tick(void *arg)
{
    timg_dev_t *hw = arg;
    timer_ll_clear_intr_status(hw, TIMER_LL_EVENT_ALARM(0));
    const uint32_t played = stream.played;
    const int16_t *next = stream.next;
    int32_t x;
    if (__builtin_expect(played < stream.limit, 1)) {
        hw->hw_timer[0].config.val = stream.alarm;
        x = *next++;
    } else {
        const uint32_t published = stream.published;
        const uint32_t left = published - played;
        const uint32_t eof = stream.eos;
        if (left <= RAMP && (!eof || !left)) {
            write_pwm(MID);
            if (eof) {
                // The alarm disables itself on match. No further interrupt until start.
                stream.ended_us = esp_timer_get_time();
                BARRIER();
                stream.done = true;
            } else {
                hw->hw_timer[0].config.val = stream.alarm;
                ++stream.missing;
            }
            return;
        }

        hw->hw_timer[0].config.val = stream.alarm;
        x = *next++;
        const uint32_t edge = played < left - 1 ? played : left - 1;
        if (edge < RAMP) x = x * (int32_t)edge / RAMP;
        if (next == stream.end) next = stream.pcm;
        if (!eof && left - 1 < stream.min_queued) stream.min_queued = left - 1;

        // A publish only adds samples. Until the smaller bound, the reader
        // cannot wrap, enter either ramp or lower min_queued, even if EOS is
        // published meanwhile. Leave the last physical slot to this path.
        const uint32_t keep = eof ? RAMP : stream.min_queued;
        if (played + 1 >= RAMP && left > keep) {
            const uint32_t ready = left - 1 - keep;
            const uint32_t linear = (uint32_t)(stream.end - next) - 1;
            stream.limit = played + 1 + (ready < linear ? ready : linear);
        }
    }
    write_pwm((MID * 256 + x + 128) >> 8);
    stream.next = next;
    BARRIER();
    stream.played = played + 1;
}

void audio_init(void)
{
    const ledc_timer_config_t pwm = {
        .speed_mode = LEDC_LOW_SPEED_MODE, .timer_num = LEDC_TIMER_0,
        .duty_resolution = LEDC_TIMER_9_BIT, .freq_hz = PWM_HZ, .clk_cfg = LEDC_USE_APB_CLK,
    };
    const ledc_channel_config_t output = {
        .gpio_num = AUDIO_GPIO, .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0, .timer_sel = LEDC_TIMER_0, .duty = MID,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&pwm));
    ESP_ERROR_CHECK(ledc_channel_config(&output));
    stream.ledc0 = REG_READ(LEDC_LSCH0_CONF0_REG) | LEDC_PARA_UP_LSCH0;
    stream.ledc1 = REG_READ(LEDC_LSCH0_CONF1_REG) | LEDC_DUTY_START_LSCH0;

    // IDF owns the allocation, clocks, watchdog sharing, and timer lifecycle.
    // Only the alarm ISR replaces the generic capture/lock/callback path.
    const gptimer_config_t timer = {
        .clk_src = GPTIMER_CLK_SRC_APB, .direction = GPTIMER_COUNT_UP, .resolution_hz = TIMER_HZ,
    };
    const gptimer_alarm_config_t alarm = {
        .alarm_count = TIMER_HZ / SAMPLE_HZ, .reload_count = 0, .flags.auto_reload_on_alarm = true,
    };
    ESP_ERROR_CHECK(gptimer_new_timer(&timer, &clock_timer));
    ESP_ERROR_CHECK(gptimer_set_alarm_action(clock_timer, &alarm));
    ESP_ERROR_CHECK(gptimer_enable(clock_timer));
    int group;
    ESP_ERROR_CHECK(gptimer_get_group_id(clock_timer, &group));
    peripheral = TIMER_LL_GET_HW(group);
    stream.alarm = (peripheral->hw_timer[0].config.val & ~TIMG_T0_DIVCNT_RST)
            | TIMG_T0_EN | TIMG_T0_ALARM_EN;
    const int source = group ? ETS_TG1_T0_LEVEL_INTR_SOURCE : ETS_TG0_T0_LEVEL_INTR_SOURCE;
    ESP_ERROR_CHECK(esp_intr_alloc(source, ESP_INTR_FLAG_IRAM | ESP_INTR_FLAG_LEVEL3 |
                                   ESP_INTR_FLAG_INTRDISABLED, sample_tick, peripheral, &interrupt));
    timer_ll_enable_intr(peripheral, TIMER_LL_EVENT_ALARM(0), true);
}

static bool valid_buffer(const int16_t *data, uint32_t n)
{
    return data && !((uintptr_t)data & 1) && n && n <= 1024 * 1024
           && esp_ptr_in_dram(data) && esp_ptr_in_dram((const void *)((uintptr_t)data + 2 * n - 1));
}

static void prepare(const int16_t *data, uint32_t capacity)
{
    // IRQ is disabled. Keep the hardware configuration captured during init.
    stream.limit = stream.published = stream.played = 0;
    stream.eos = stream.done = false;
    stream.missing = 0;
    stream.ended_us = 0;
    stream.next = data;
    stream.end = data + capacity;
    memset(&producer, 0, sizeof(producer));
    stream.pcm = data;
    stream.capacity = capacity;
    stream.min_queued = UINT32_MAX;
    producer.open = true;
}

esp_err_t audio_stream_begin(int16_t *ring, uint32_t capacity, uint32_t prefill)
{
    if (!clock_timer || producer.open) return ESP_ERR_INVALID_STATE;
    if (capacity <= RAMP || prefill > capacity || !valid_buffer(ring, capacity))
        return ESP_ERR_INVALID_ARG;
    prepare(ring, capacity);
    producer.ring = ring;
    producer.prefill = prefill > RAMP ? prefill : RAMP + 1;
    return ESP_OK;
}

int audio_stream_raise_prefill(uint32_t samples)
{
    if (!producer.open || producer.started || samples > stream.capacity ||
        samples <= producer.prefill) return 0;
    producer.prefill = samples;
    return 1;
}

static esp_err_t start_timer(void)
{
    esp_err_t err = gptimer_set_raw_count(clock_timer, 0);
    if (err != ESP_OK) return err;
    timer_ll_clear_intr_status(peripheral, TIMER_LL_EVENT_ALARM(0));
    BARRIER();
#if CH8_C3_FAST_PWM_IRQ
    const int irq = esp_intr_get_intno(interrupt);
    pwm_irq_match = (irq >= 1 && irq <= 31) ? 0x80000000u | (uint32_t)irq : 0;
#if CH8_FAST_IRQ_TRACE
    pwm_irq_hits = 0;
#endif
#endif
    err = esp_intr_enable(interrupt);
    if (err != ESP_OK) {
#if CH8_C3_FAST_PWM_IRQ
        pwm_irq_match = 0;
#endif
        return err;
    }
    producer.started_us = esp_timer_get_time();
    err = gptimer_start(clock_timer);
    if (err != ESP_OK) {
#if CH8_C3_FAST_PWM_IRQ
        pwm_irq_match = 0;
#endif
        esp_intr_disable(interrupt);
        return err;
    }
    producer.started = true;
    return ESP_OK;
}

static esp_err_t stop_timer(void)
{
    esp_err_t result = ESP_OK;
    if (producer.started) {
        // Quiesce the dedicated IRQ before touching state or resetting the ring.
#if CH8_C3_FAST_PWM_IRQ
        pwm_irq_match = 0;
#endif
        esp_err_t irq_err = esp_intr_disable(interrupt);
        result = gptimer_stop(clock_timer);
        if (result == ESP_OK) result = irq_err;
        timer_ll_clear_intr_status(peripheral, TIMER_LL_EVENT_ALARM(0));
        write_pwm(MID);
#if CH8_C3_FAST_PWM_IRQ && CH8_FAST_IRQ_TRACE
        printf("IRQ_FAST hits=%lu\n", (unsigned long)pwm_irq_hits);
#endif
    }
    producer.open = producer.started = false;
    return result;
}

void audio_stream_abort(void)
{
    if (producer.open) (void)stop_timer();
}

uint32_t audio_stream_queued(void)
{
    return producer.open ? stream.published - stream.played : 0;
}

// The producer can continue a dialogue before committing EOS. Start an
// already-complete short opening here if it did not hit the lead target.
esp_err_t audio_stream_arm(void)
{
    if (!producer.open || stream.eos || !stream.published) return ESP_ERR_INVALID_STATE;
    return producer.started ? ESP_OK : start_timer();
}

uint32_t audio_stream_minimum(void)
{
    return stream.min_queued;
}

// Block only on a full queue or while draining EOS. Bound the wait even if
// no interrupt ever arrives, and allow the idle task to service the watchdog.
static esp_err_t wait_for_progress(bool draining)
{
    int64_t since = esp_timer_get_time(), last = since, now;
    uint32_t prior = stream.played;
    do {
        vTaskDelay(1);
        ch8_console_poll();
        now = esp_timer_get_time();
        const uint32_t played = stream.played;
        if (played != prior) {
            prior = played;
            last = now;
        } else if (now - last >= STALL_US && !stream.done) {
            return ESP_ERR_TIMEOUT;
        }
    } while (draining ? !stream.done : audio_stream_queued() == stream.capacity);
    if (!draining) producer.wait_us += now - since;
    return ESP_OK;
}

esp_err_t audio_stream_push(const int16_t *samples, uint32_t count)
{
    if (!producer.open || stream.eos) return ESP_ERR_INVALID_STATE;
    if ((!samples && count) || count > UINT32_MAX - stream.published)
        return ESP_ERR_INVALID_ARG;
    while (count) {
        const uint32_t room = stream.capacity - audio_stream_queued();
        if (!room) {
            if (!producer.started) return ESP_ERR_INVALID_STATE;
            esp_err_t err = wait_for_progress(false);
            if (err != ESP_OK) {
                audio_stream_abort();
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
            esp_err_t err = start_timer();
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
        if (!producer.started) result = start_timer();
        if (result == ESP_OK && !stream.done) result = wait_for_progress(true);
    }
    esp_err_t stopped = stop_timer();
    if (stats) {
        *stats = (audio_stream_stats_t) {
            .underrun_samples = stream.missing,
            .min_queued = stream.min_queued == UINT32_MAX ? stream.published : stream.min_queued,
            .played = stream.played,
            .started_us = producer.started_us,
            .elapsed_us = stream.done ? stream.ended_us - producer.started_us : 0,
            .wait_us = producer.wait_us,
        };
    }
    return result != ESP_OK ? result : stopped;
}

esp_err_t audio_play(const int16_t *pcm, uint32_t count)
{
    if (!clock_timer || producer.open) return ESP_ERR_INVALID_STATE;
    if (!valid_buffer(pcm, count)) return ESP_ERR_INVALID_ARG;
    prepare(pcm, count);
    stream.published = count;
    return audio_stream_end(NULL);
}
