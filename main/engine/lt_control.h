#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// One synthesis task owns both the console and the renderer. Inline tags
// affect only the current utterance. Standalone control lines also update
// the defaults for future utterances. Voice selection is independent.
typedef struct {
    uint8_t s,t,e,p,c,w,j,b,f,m;
} lt_control_t;

// m1..m6 are speech presets. Legacy m0 remains valid. P8 headers and
// acoustic weight tables have only four base profiles. Preserve the
// original preset ID in the control state for live rendering and ACKs.
enum { LT_CTRL_MAX_PRESET=6 };
static inline uint8_t lt_ctrl_base_style(unsigned preset)
{
    if(preset<=3)return (uint8_t)preset;
    return preset<=LT_CTRL_MAX_PRESET ? (uint8_t)(preset-3) : 3;
}

#define LT_CTRL_INITIAL {15,5,5,5,5,5,5,5,5,3}
#ifdef LT_CONTROL_IMPLEMENTATION
lt_control_t lt_ctrl_default=LT_CTRL_INITIAL;
lt_control_t lt_ctrl_current=LT_CTRL_INITIAL;
uint32_t lt_ctrl_version=1;
#else
extern lt_control_t lt_ctrl_default,lt_ctrl_current;
extern uint32_t lt_ctrl_version;
#endif

static inline void lt_ctrl_apply(const lt_control_t *state)
{
    lt_ctrl_current=*state;
    ++lt_ctrl_version;
}

static inline void lt_ctrl_begin(int style)
{
    lt_control_t state=lt_ctrl_default;
    // Existing entry points pass 3. Honor an explicit alternate profile
    // when one is requested by a direct caller of the engine API.
    if((unsigned)style<3u)state.m=(uint8_t)style;
    lt_ctrl_apply(&state);
}

// Parse one ASCII tag at p[0], consuming no bytes past ']'. A valid tag
// changes only its own field in an initialized *out. Pass NULL to scan.
// Return bytes consumed, zero for text/voice, -1 for a partial packet or
// -2 for a malformed control. Do not misinterpret [speed] or [radio].
static inline int lt_ctrl_parse(const char *p,size_t n,bool final,lt_control_t *out)
{
    if(!n || p[0]!='[')return 0;
    if(n<2)return final?0:-1;
    unsigned limit=10;
    size_t offset;
    switch(p[1]){
    case 's':offset=offsetof(lt_control_t,s);limit=30;break;
    case 't':offset=offsetof(lt_control_t,t);break;
    case 'e':offset=offsetof(lt_control_t,e);break;
    case 'p':offset=offsetof(lt_control_t,p);break;
    case 'c':offset=offsetof(lt_control_t,c);break;
    case 'w':offset=offsetof(lt_control_t,w);break;
    case 'j':offset=offsetof(lt_control_t,j);break;
    case 'b':offset=offsetof(lt_control_t,b);break;
    case 'f':offset=offsetof(lt_control_t,f);break;
    case 'm':offset=offsetof(lt_control_t,m);limit=LT_CTRL_MAX_PRESET;break;
    case 'r':
        if(n<3)return final?-2:-1;
        if(p[2]==']'){
            const lt_control_t reset=LT_CTRL_INITIAL;
            if(out)*out=reset;
            return 3;
        }
        return (p[2]>='0' && p[2]<='9')?-2:0;
    default:return 0;
    }
    if(n<3)return final?-2:-1;
    if(p[2]<'0' || p[2]>'9'){
        const char c=p[2];
        return (c==']' || c=='-' || c=='+' || c==' ' || c=='\t' || c=='.')?-2:0;
    }
    unsigned value=(unsigned)(p[2]-'0');
    size_t i=3;
    if(i<n && p[i]>='0' && p[i]<='9'){
        value=10u*value+(unsigned)(p[i]-'0');
        ++i;
    }
    if(value>limit)return -2;
    if(i==n)return final?-2:-1;
    if(p[i]!=']')return -2;
    if(out)((unsigned char*)out)[offset]=(unsigned char)value;
    return (int)i+1;
}

#ifdef __cplusplus
}
#endif
