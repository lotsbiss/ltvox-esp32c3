#pragma once
#include <stdint.h>
#include "stream8.h"
#ifndef CH8_FLOW_FIRST_VOC
#define CH8_FLOW_FIRST_VOC 4
#endif
#if CH8_FLOW_FIRST_VOC < 1 || CH8_FLOW_FIRST_VOC > 16
#error CH8_FLOW_FIRST_VOC must be between 1 and 16
#endif

// Single producer. The PCM ring is separate. After the token bank, the
// transient region holds either Wide + AcousticTemp, or the two vocoder
// workspaces. The input queue can be reused after its lookahead has moved
// to the acoustic panel. Stream and the PCM ring never overlap the queue.
enum {
    C3_HOP = 200,
    C3_BANK_BYTES = 168*256,
    C3_WORK_OFFSET = 3*144*32,
    C3_VOC_OFFSET = 63376,  // S3 VocScratch::Wide with vector-aligned rows
#ifdef CH8_FLOW_REUSE
    // The 34-frame bank is live only through the end of vocoder encoding.
    // Spectrum projection and rendering may consume the whole trailing bank.
    C3_FLOW_SCRATCH = 66912,
#else
    C3_FLOW_SCRATCH = 100832 + 1616,
#endif
    C3_WIDE_BYTES = C3_FLOW_SCRATCH + 2656,
    C3_WORK_BYTES = C3_BANK_BYTES + C3_WIDE_BYTES + 12560
};
#ifdef __cplusplus
extern "C" {
#endif
extern uint8_t* ch8_wide_buf;
extern uint8_t* ch8_s3_tile;
extern uint8_t ch8_voc_buf[];
extern int ch8_overflow;
extern int64_t ch8_acoustic_us;
void ch8_service(void);
void ch8_preload(const void *data, unsigned bytes);
void ch8_stage_begin(void);
int ch8_stage_plan(const void* acoustic,size_t a_bytes,const void* vocoder,size_t v_bytes,
                   const void* plan,size_t plan_bytes,void* arena,size_t room,
                   Ch8PcmSink emit,void* user);
int ch8_stage_end(void);
// 0 and 1 bracket a vocoder batch of n output frames. 2 starts a P8 chunk
// with n language spans. 7 reports the duration of the just-encoded span.
// 8 gives the number of phones across the upcoming plan, before event 2.
void ch8_flow_stage(int kind,int n);
#ifdef __cplusplus
}
#endif
