#pragma once

#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { SAMPLE_HZ = 16000, AUDIO_GPIO = 10, PWM_HZ = 156250 };

typedef struct {
    uint32_t underrun_samples; // missing ticks, filled with 50% duty
    uint32_t min_queued;       // smallest pre-EOS backlog, including 80 held samples
    uint32_t played;           // only real PCM samples count
    int64_t started_us;        // absolute esp_timer time of timer start, or zero
    int64_t elapsed_us;        // timer start through the final 50% duty tick
    int64_t wait_us;           // time blocked in push() for free ring space
} audio_stream_stats_t;

void audio_init(void);
esp_err_t audio_play(const int16_t *pcm, uint32_t count);

// PDM can reclaim a ring slot as soon as its PCM has been copied to DMA.
// audio_stream_queued() still counts unplayed samples, including DMA.
#if LTVOX_PDM
enum { PDM_DMA_SAMPLES = 300 };
#endif

// One producer task, single-core ESP32-C3. All sizes are sample counts.
// The caller owns the internal DRAM ring from begin() through end()/abort().
// A stream must fit within UINT32_MAX samples. The ISR never alters PCM.
// A prefill smaller than 81 is rounded up. A short stream starts at end().
esp_err_t audio_stream_begin(int16_t *ring, uint32_t capacity, uint32_t prefill);
// Producer only, before the timer starts. Never stalls active playback.
int audio_stream_raise_prefill(uint32_t samples);
esp_err_t audio_stream_push(const int16_t *samples, uint32_t count);
esp_err_t audio_stream_end(audio_stream_stats_t *stats);
void audio_stream_abort(void);
uint32_t audio_stream_queued(void);

#ifdef __cplusplus
}
#endif
