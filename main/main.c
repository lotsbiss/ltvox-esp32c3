#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include "opt/flow_pwm/audio.h"
#include "esp_heap_caps.h"
#include "esp_rom_crc.h"
#include "esp_rom_serial_output.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "live8.h"
#include "tri_voice.h"
#include "tri_uart.h"

extern const uint8_t ch8_acoustic[], ch8_acoustic_end[], ch8_vocoder[], ch8_vocoder_end[];
extern const uint8_t ch8_lex[], ch8_lex_end[];
static const char demo[] = "Keep the wings level. 对，稳稳地往前飞。";
#include "rt/c3_arena.h"
#include "hal/cache_hal.h"
#include "hal/cache_ll.h"
#include "soc/extmem_reg.h"
static bool prefetch=true;
static unsigned hints;

// The C3 has one cache shared by the instruction and data buses. Never
// wait for preload or interrupt an existing automatic/manual request.
void __attribute__((noinline,section(".iram1.ch8_hint")))
ch8_preload(const void *data, unsigned bytes) {
    if(!prefetch || !bytes || bytes>13824) return;
    uintptr_t lo=(uintptr_t)data & ~(uintptr_t)31;
    uintptr_t hi=((uintptr_t)data+bytes+31) & ~(uintptr_t)31;
    if(lo<0x3c000000u || hi>0x3c800000u || hi<=lo) return;
    const uint32_t busy=REG_READ(EXTMEM_ICACHE_PRELOAD_CTRL_REG);
    if((busy & (EXTMEM_ICACHE_PRELOAD_DONE|EXTMEM_ICACHE_PRELOAD_ENA))!=EXTMEM_ICACHE_PRELOAD_DONE ||
       (REG_READ(EXTMEM_ICACHE_AUTOLOAD_CTRL_REG)&EXTMEM_ICACHE_AUTOLOAD_ENA))return;
    cache_hal_preload(CACHE_LL_LEVEL_EXT_MEM,CACHE_TYPE_ALL,lo,hi-lo,CACHE_PRELOAD_ORDER_ASCENDING);
    ++hints;
}
uint8_t* ch8_wide_buf; // Bound to the caller's arena in ch8_stage_plan.
_Alignas(16) uint8_t ch8_voc_buf[C3_WORK_OFFSET + C3_WORK_BYTES];
#define work (ch8_voc_buf+C3_WORK_OFFSET)
int ch8_overflow;
int64_t ch8_acoustic_us;
static int64_t last_yield;
static void poll_source(void);
void ch8_service(void) {
    poll_source();
    int64_t t=esp_timer_get_time();
    if(t-last_yield>=500000) {
        vTaskDelay(1);
        last_yield=t;
    }
}
#include "flow_app.inc"
