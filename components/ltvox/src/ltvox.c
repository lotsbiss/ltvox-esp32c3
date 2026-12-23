// SPDX-License-Identifier: Apache-2.0
#include "ltvox.h"
#include "ltvox/stream.h"
#include "../extras/ltvox_console.h"

#include <stdatomic.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "c3_arena.h"
#include "flow_text.h"
#include "tri_voice.h"

// Cache hints are optional. Keep the parser, SIMD and PSRAM paths usable
// on systems without this version of the private cache HAL.
#if ESP_IDF_VERSION_MAJOR == 6 && ESP_IDF_VERSION_MINOR == 1 && \
    __has_include("hal/cache_hal.h") && __has_include("hal/cache_ll.h")
#define LTVOX_CACHE_HINTS 1
#include "hal/cache_hal.h"
#include "hal/cache_ll.h"
#include "soc/soc.h"
#else
#define LTVOX_CACHE_HINTS 0
#endif

extern const uint8_t ch8_acoustic[], ch8_acoustic_end[], ch8_vocoder[], ch8_vocoder_end[];
extern const uint8_t ch8_lex[], ch8_lex_end[];
extern unsigned ltvox_prepare_s3(void);
extern void ltvox_release_s3(void);

enum { WORKER_STACK_BYTES = 12288 };
_Static_assert((int)C3_HOP == (int)LTVOX_FRAME_SAMPLES, "PCM frame size");

uint8_t *ch8_wide_buf;
uint8_t *ch8_s3_tile;
_Alignas(16) uint8_t ch8_voc_buf[C3_WORK_OFFSET];
int ch8_overflow;
int64_t ch8_acoustic_us;

static atomic_flag busy = ATOMIC_FLAG_INIT;
static struct {
    uint8_t *work;
    ltvox_info_t info;
    TaskHandle_t worker;
    SemaphoreHandle_t wake, done;
    void (*run)(void *);
    void *arg;
} engine;

static const ltvox_console_hooks_t *hooks;
static int64_t last_yield;
static bool prefetch;
static unsigned hints;

// S3 has separate instruction and data caches. Only hint read-only model data.
void ch8_preload(const void *data, unsigned bytes) {
#if LTVOX_CACHE_HINTS
    if (!prefetch || !bytes || bytes > 13824) return;
    const uintptr_t mask = CONFIG_ESP32S3_DATA_CACHE_LINE_SIZE - 1u;
    const uintptr_t lo = (uintptr_t)data & ~mask;
    const uintptr_t hi = ((uintptr_t)data + bytes + mask) & ~mask;
    if (lo < SOC_DROM_LOW || hi > SOC_DROM_HIGH || hi <= lo) return;
    if (cache_ll_l1_is_dcache_preload_busy(0) || cache_ll_l1_is_dcache_autoload_enabled()) return;
    cache_hal_preload(CACHE_LL_LEVEL_EXT_MEM, CACHE_TYPE_DATA, lo, hi-lo, CACHE_PRELOAD_ORDER_ASCENDING);
    ++hints;
#else
    (void)data;
    (void)bytes;
#endif
}

void ch8_service(void)
{
    if (hooks && hooks->poll) hooks->poll();
    int64_t now = esp_timer_get_time();
    if (now - last_yield >= 500000) {
        vTaskDelay(1);
        last_yield = now;
    }
}

void ch8_flow_stage(int kind, int n)
{
    if (hooks && hooks->stage) hooks->stage(kind, n);
}

unsigned ch8_voice_pending(void)
{
    return hooks && hooks->voice_pending ? hooks->voice_pending() : 0;
}

bool ch8_voice_can_switch(unsigned phones)
{
    return hooks && hooks->voice_can_switch && hooks->voice_can_switch(phones);
}

void ch8_voice_applied(unsigned id, unsigned offset)
{
    if (hooks && hooks->voice_applied) hooks->voice_applied(id, offset);
}

int ltvox_validate_tags(const char *text, size_t size)
{
    return ch8_validate_tags(text, size);
}

unsigned ltvox_cn_tag_width(const char *text, size_t size)
{
    return ch8_cn_role(text, size) ? CH8_CN_TAG_BYTES : 0;
}

// No use of the calling task's notification slot. The caller keeps the
// stack-owned request alive until the worker has finished every callback.
static void worker_main(void *unused)
{
    (void)unused;
    for (;;) {
        if (xSemaphoreTake(engine.wake, portMAX_DELAY) == pdTRUE) {
            engine.run(engine.arg);
            xSemaphoreGive(engine.done);
        }
    }
}

static void dispatch(void (*run)(void *), void *arg)
{
    if (!engine.worker) {
        run(arg);
        return;
    }
    engine.run = run;
    engine.arg = arg;
    xSemaphoreGive(engine.wake);
    while (xSemaphoreTake(engine.done, portMAX_DELAY) != pdTRUE) {}
    engine.arg = NULL;
    engine.run = NULL;
}

static void prepare_weights(void *unused)
{
    (void)unused;
    engine.info.packed_bytes = ltvox_prepare_s3();
}

static uint8_t *allocate(size_t bytes, uint32_t caps)
{
    caps |= MALLOC_CAP_8BIT;
    if (heap_caps_get_largest_free_block(caps) < bytes + 32) return NULL;
    return heap_caps_aligned_calloc(16, 1, bytes, caps);
}

static void release(void)
{
    if (engine.worker) vTaskDelete(engine.worker);
    if (engine.wake) vSemaphoreDelete(engine.wake);
    if (engine.done) vSemaphoreDelete(engine.done);
    ltvox_release_s3();
    heap_caps_free(ch8_s3_tile);
    heap_caps_free(engine.work);
    ch8_s3_tile = ch8_wide_buf = NULL;
    memset(&engine, 0, sizeof(engine));
    lt_control_t defaults = LT_CTRL_INITIAL;
    lt_ctrl_default = defaults;
    lt_ctrl_apply(&defaults);
}

static bool on_cpu0(void)
{
#if CONFIG_FREERTOS_UNICORE
    return true;
#else
    // A direct caller must stay on CPU0 for the whole synthesis, including
    // waits in the PCM callback. An unpinned task can use the default worker.
    return xTaskGetCoreID(xTaskGetCurrentTaskHandle()) == 0;
#endif
}

static esp_err_t initialize(const ltvox_config_t *cfg)
{
    if (engine.work) return ESP_ERR_INVALID_STATE;
    if ((unsigned)cfg->memory > LTVOX_MEMORY_HYBRID) return ESP_ERR_INVALID_ARG;
    if (cfg->use_caller_task && !on_cpu0()) return ESP_ERR_INVALID_STATE;
    if (ch8_sample_rate() != LTVOX_SAMPLE_RATE_HZ || ch8_voice_bytes() > C3_WORK_BYTES)
        return ESP_ERR_INVALID_SIZE;

    if (cfg->memory == LTVOX_MEMORY_AUTO || cfg->memory == LTVOX_MEMORY_COMPACT) {
        engine.work = allocate(C3_WORK_BYTES, MALLOC_CAP_SPIRAM);
        engine.info.workspace_in_psram = engine.work != NULL;
    }
    if (!engine.work && cfg->memory != LTVOX_MEMORY_COMPACT)
        engine.work = allocate(C3_WORK_BYTES, MALLOC_CAP_INTERNAL);
    if (!engine.work) return ESP_ERR_NO_MEM;
    engine.info.workspace_bytes = C3_WORK_BYTES;
    engine.info.simd = LTVOX_SIMD;
    if (!cfg->use_caller_task) {
        engine.wake = xSemaphoreCreateBinary();
        engine.done = xSemaphoreCreateBinary();
        if (!engine.wake || !engine.done ||
            xTaskCreatePinnedToCore(worker_main, "ltvox", WORKER_STACK_BYTES, NULL,
                                    tskIDLE_PRIORITY + 1, &engine.worker, 0) != pdPASS) {
            release();
            return ESP_ERR_NO_MEM;
        }
        engine.info.uses_worker = true;
    }
    // Allocate the optional fast tile last. A small internal heap can
    // always reuse the same scratch region in the external workspace.
    if (cfg->memory == LTVOX_MEMORY_AUTO && engine.info.workspace_in_psram) {
        ch8_s3_tile = allocate(C3_WIDE_BYTES, MALLOC_CAP_INTERNAL);
        if (ch8_s3_tile) engine.info.extra_internal_bytes = C3_WIDE_BYTES;
    }
    if (cfg->memory != LTVOX_MEMORY_INTERNAL &&
        heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT))
        dispatch(prepare_weights, NULL);
    return ESP_OK;
}

esp_err_t ltvox_init(const ltvox_config_t *config)
{
    if (atomic_flag_test_and_set(&busy)) return ESP_ERR_INVALID_STATE;
    const ltvox_config_t defaults = {0};
    esp_err_t ret = initialize(config ? config : &defaults);
    atomic_flag_clear(&busy);
    return ret;
}

esp_err_t ltvox_deinit(void)
{
    if (atomic_flag_test_and_set(&busy)) return ESP_ERR_INVALID_STATE;
    esp_err_t ret = engine.work ? ESP_OK : ESP_ERR_INVALID_STATE;
    if (ret == ESP_OK) release();
    atomic_flag_clear(&busy);
    return ret;
}

esp_err_t ltvox_get_info(ltvox_info_t *info)
{
    if (!info) return ESP_ERR_INVALID_ARG;
    if (atomic_flag_test_and_set(&busy)) return ESP_ERR_INVALID_STATE;
    esp_err_t ret = engine.work ? ESP_OK : ESP_ERR_INVALID_STATE;
    if (ret == ESP_OK) *info = engine.info;
    atomic_flag_clear(&busy);
    return ret;
}

typedef struct {
    const ltvox_request_t *request;
    ltvox_stats_t stats;
    esp_err_t error;
} job_t;

static int emit(void *context, const int16_t *pcm, int count)
{
    job_t *job = context;
    const ltvox_request_t *r = job->request;
    if (job->error != ESP_OK) return -1;
    if (count != LTVOX_FRAME_SAMPLES) {
        job->error = ESP_ERR_INVALID_SIZE;
        return -1;
    }
    job->error = r->output(pcm, (size_t)count, r->user);
    if (job->error != ESP_OK) return -1;
    job->stats.samples += count;
    if (job->stats.samples % (16 * LTVOX_FRAME_SAMPLES) == 0) ch8_service();
    return 0;
}

static void synthesize(void *context)
{
    job_t *job = context;
    const ltvox_request_t *r = job->request;
    const Ch8Voice voice = {
        ch8_acoustic, (size_t)(ch8_acoustic_end - ch8_acoustic),
        ch8_vocoder, (size_t)(ch8_vocoder_end - ch8_vocoder),
        ch8_lex, (size_t)(ch8_lex_end - ch8_lex)
    };
    Ch8Utterance stat = {0};
    hints = 0;
    prefetch = !r->disable_prefetch;
    last_yield = esp_timer_get_time();
    ch8_voice_select(r->voice ? r->voice : 1);
    int rc;
    if (r->read) {
        rc = ch8_say_source(&voice, r->read, r->source, 3, engine.work,
                            C3_WORK_BYTES, emit, job, &stat);
    } else {
        rc = ch8_say_utf8(&voice, r->text, r->bytes, 3, engine.work,
                          C3_WORK_BYTES, emit, job, &stat);
    }
    job->stats.engine_status = rc;
    job->stats.chunks = stat.chunks;
    job->stats.consumed = stat.consumed;
    job->stats.prefetches = hints;
    if (rc && job->error == ESP_OK) {
        job->error = rc == -3 || rc == CH8_READ_ERROR || rc < CH8_TAG_ERROR
                   ? ESP_FAIL : ESP_ERR_INVALID_ARG;
    }
}

esp_err_t ltvox_synthesize_live(const ltvox_request_t *r, ltvox_stats_t *stats,
                               const ltvox_console_hooks_t *console)
{
    if (stats) *stats = (ltvox_stats_t){0};
    if (!r || !r->output || r->voice > 3 || (!!r->text == !!r->read) ||
        (r->text && !r->bytes)) return ESP_ERR_INVALID_ARG;
    if (atomic_flag_test_and_set(&busy)) return ESP_ERR_INVALID_STATE;
    esp_err_t ret = ESP_ERR_INVALID_STATE;
    if (engine.work && (engine.worker ? !console : on_cpu0())) {
        job_t job = {.request = r};
        hooks = console;
        dispatch(synthesize, &job);
        hooks = NULL;
        if (stats) *stats = job.stats;
        ret = job.error;
    }
    atomic_flag_clear(&busy);
    return ret;
}

esp_err_t ltvox_synthesize(const ltvox_request_t *r, ltvox_stats_t *stats)
{
    return ltvox_synthesize_live(r, stats, NULL);
}

esp_err_t ltvox_say_n(const char *text, size_t bytes, ltvox_pcm_cb_t output, void *user)
{
    const ltvox_request_t r = {.text = text, .bytes = bytes, .output = output, .user = user};
    return ltvox_synthesize(&r, NULL);
}

esp_err_t ltvox_say(const char *text, ltvox_pcm_cb_t output, void *user)
{
    return text ? ltvox_say_n(text, strlen(text), output, user) : ESP_ERR_INVALID_ARG;
}
