// SPDX-License-Identifier: Apache-2.0
#include <inttypes.h>
#include <stdio.h>
#include "esp_rom_crc.h"
#include "ltvox.h"

typedef struct {
    uint32_t samples;
    uint32_t crc;
} capture_t;

// Replace the CRC calculation with a synchronous write to the host audio
// pipeline, or copy these samples to a queue consumed by another task.
static esp_err_t on_pcm(const int16_t *pcm, size_t count, void *user)
{
    capture_t *out = user;
    out->crc = esp_rom_crc32_le(out->crc, (const uint8_t *)pcm, count * sizeof(*pcm));
    out->samples += count;
    return ESP_OK;
}

void app_main(void)
{
    capture_t out = {0};
    ESP_ERROR_CHECK(ltvox_init(NULL));
    ESP_ERROR_CHECK(ltvox_say("[02][m2]下一站，重庆北站。", on_pcm, &out));
    printf("PCM samples=%" PRIu32 " crc32=%08" PRIx32 "\n", out.samples, out.crc);
    // A real application can keep the engine initialized between calls.
    ESP_ERROR_CHECK(ltvox_deinit());
}
