#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include "opt/flow_pdm/audio.h"
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"
#include "esp_rom_crc.h"
#include "esp_rom_serial_output.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ltvox.h"
#include "ltvox/stream.h"
#include "ltvox_console.h"
#include "tri_uart.h"

static const char demo[] = "Keep the wings level. 对，稳稳地往前飞。";
_Static_assert((int)SAMPLE_HZ == (int)LTVOX_SAMPLE_RATE_HZ, "PCM rate");
#if !CONFIG_IDF_TARGET_ESP32S3 || !CONFIG_FREERTOS_UNICORE || !CONFIG_ESP_MAIN_TASK_AFFINITY_CPU0
#error "ESP32-S3 single-core build required. Set CONFIG_FREERTOS_UNICORE=y and use CPU0."
#endif
#if LTVOX_PSRAM_RING && (!CONFIG_SPIRAM || (!CONFIG_SPIRAM_MODE_OCT && !LTVOX_QEMU_QUAD))
#error "R8 requires octal PSRAM. For internal RAM use LTVOX_PROFILE=sram."
#endif
#if LTVOX_QEMU_QUAD
static bool prefetch;
#else
static bool prefetch=true;
#endif
static unsigned hints;

#include "flow_app.inc"
