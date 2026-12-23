// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { LTVOX_SAMPLE_RATE_HZ = 16000, LTVOX_FRAME_SAMPLES = 200 };

// The PCM buffer is borrowed until the callback returns. Consume it or
// copy it into your queue. Return ESP_OK to continue, or any error to stop.
// count is the number of signed 16-bit mono samples, not bytes.
typedef esp_err_t (*ltvox_pcm_cb_t)(const int16_t *pcm, size_t count, void *user);

typedef enum {
    LTVOX_MEMORY_AUTO = 0,  // Prefer PSRAM, use internal RAM if unavailable.
    LTVOX_MEMORY_COMPACT,   // Keep the workspace and temporary tile in PSRAM.
    LTVOX_MEMORY_INTERNAL,  // No external RAM or prepacked weight cache.
    LTVOX_MEMORY_HYBRID,    // Internal workspace with optional PSRAM weights.
} ltvox_memory_t;

typedef struct {
    ltvox_memory_t memory;
    bool use_caller_task;    // Direct mode requires a CPU0 task with ample stack.
} ltvox_config_t;

typedef struct {
    size_t workspace_bytes;
    size_t extra_internal_bytes;   // Optional fast tile outside the workspace.
    size_t packed_bytes;           // Cached matrices and lookup index.
    bool workspace_in_psram;
    bool uses_worker;
    bool simd;
} ltvox_info_t;

// One engine per device. NULL uses AUTO and one CPU0 worker with its own
// stack. No UART, GPIO, audio driver, filesystem or partition setup.
// All operations are synchronous task-context calls. Concurrent/nested
// operations return ESP_ERR_INVALID_STATE instead of waiting on the engine.
esp_err_t ltvox_init(const ltvox_config_t *config);
esp_err_t ltvox_get_info(ltvox_info_t *info);

// Plain UTF-8 or inline tags such as "[02][m2]下一站到了。".
// The text and user context must remain valid until the call returns.
// An output error is propagated unchanged. Previously delivered PCM remains valid
// in the application's own copies. _n accepts a non-NUL-terminated slice.
esp_err_t ltvox_say(const char *text, ltvox_pcm_cb_t output, void *user);
esp_err_t ltvox_say_n(const char *text, size_t bytes, ltvox_pcm_cb_t output, void *user);

// Release the engine's optional worker and all dynamic buffers.
esp_err_t ltvox_deinit(void);

#ifdef __cplusplus
}
#endif
