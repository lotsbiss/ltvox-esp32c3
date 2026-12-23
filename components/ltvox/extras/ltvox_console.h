// SPDX-License-Identifier: Apache-2.0
#pragma once
// Internal adapter for the reference console. Only its CPU0 task can use
// these hooks and switch kernels. Normal clients need only ltvox.h.
#include "ltvox/stream.h"
#include "../src/engine/lt_control.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    void (*poll)(void);
    void (*stage)(int kind, int n);
    unsigned (*voice_pending)(void);
    bool (*voice_can_switch)(unsigned phones);
    void (*voice_applied)(unsigned id, unsigned offset);
} ltvox_console_hooks_t;

esp_err_t ltvox_synthesize_live(const ltvox_request_t *request, ltvox_stats_t *stats,
                                const ltvox_console_hooks_t *hooks);
int ltvox_kernel(int mode);
int ltvox_packed(int mode);
int ltvox_validate_tags(const char *text, size_t size);
unsigned ltvox_cn_tag_width(const char *text, size_t size);

#ifdef __cplusplus
}
#endif
