// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "ltvox.h"

#ifdef __cplusplus
extern "C" {
#endif

// Return 1..capacity bytes, 0 at true EOF or a negative value on failure.
// A UTF-8 character or a tag may cross a read boundary.
typedef int (*ltvox_read_cb_t)(void *source, char *dst, size_t capacity);

typedef struct {
    uint64_t samples;       // PCM samples successfully accepted by the callback.
    uint64_t chunks;        // Fully synthesized text chunks.
    size_t consumed;        // UTF-8 bytes processed by the text frontend.
    unsigned prefetches;
    int engine_status;      // Additional diagnostic for the reference console.
} ltvox_stats_t;

typedef struct {
    // Use exactly one input. A text slice is validated before playback.
    const char *text;
    size_t bytes;
    ltvox_read_cb_t read;
    void *source;
    ltvox_pcm_cb_t output;
    void *user;
    unsigned voice;   // 0/1 = voice 01, 2 = voice 02, 3 = voice 03.
    bool disable_prefetch;
} ltvox_request_t;

// Same execution and lifetime rules as ltvox_say(). stats may be NULL.
// An input error or malformed late chunk can follow previously delivered PCM.
esp_err_t ltvox_synthesize(const ltvox_request_t *request, ltvox_stats_t *stats);

#ifdef __cplusplus
}
#endif
