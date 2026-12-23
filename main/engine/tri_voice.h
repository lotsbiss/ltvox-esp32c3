#pragma once
#include <stddef.h>

// Exact UTF-8 aliases for the three voice labels. Other Chinese
// brackets, including dates such as 【2026】, stay ordinary text.
enum { CH8_CN_TAG_BYTES=8 };
static inline unsigned ch8_cn_role(const char* s,size_t n){
    const unsigned char* b=(const unsigned char*)s;
    if(n<CH8_CN_TAG_BYTES || b[0]!=0xe3 || b[1]!=0x80 || b[2]!=0x90 ||
       b[3]!='0' || b[4]<'1' || b[4]>'3' ||
       b[5]!=0xe3 || b[6]!=0x80 || b[7]!=0x91)return 0;
    return b[4]-'0';
}

#ifdef __cplusplus
extern "C" {
#endif

// Call from the single synthesis task. Selects the voice for subsequent
// plans. An invalid id returns -1 without changing the previous selection.
int ch8_voice_select(unsigned id);
#if CH8_TRI_LIVE
// A live command has been taken. Offset counts mono PCM samples in
// this ch8_say call, including already generated, still queued audio.
// An identical id is acknowledged without restarting any work.
void ch8_voice_applied(unsigned id,unsigned offset);
unsigned ch8_voice_changes(void);
unsigned ch8_voice_offset(void);
// Internal front end to synthesis handoff. The borrowed text is valid
// only until the synchronous plan call returns.
void ch8_voice_reset(void);
void ch8_voice_context(const void* lex,size_t lex_bytes,const char* text,
                       size_t length,unsigned offset,unsigned command);
#endif

#ifdef __cplusplus
}
#endif
