// Include at the end of live8.cpp to share the actual Chunk scanner, cut
// rules and quiet-span handling of the U16 text frontend.
#include "flow_text.h"
#include "tri_terms.h"
#include "tri_voice.h"
#include "lt_control.h"

#if defined(CH8_C3_FLOW) && !defined(CH8_C3_STAGED)
extern "C" void ch8_flow_stage(int kind,int n);
#endif
#if defined(__GNUC__)
extern "C" unsigned ch8_voice_pending(void) __attribute__((weak));
#endif
namespace {
// Voice IDs are 1..3. A parameter tag returns param_tag + byte width.
// Inspect without applying: lookahead can precede an entire spoken span.
constexpr int param_tag=4;
static int tag_at(const char* s,size_t n,bool final){
    if(n<2)return final?0:-1;
    if(s[1]<'0'||s[1]>'9'){
        const int width=lt_ctrl_parse(s,n,final,nullptr);
        return width>0?param_tag+width:(width==-2?CH8_TAG_ERROR:width);
    }
    if(n<4)return final?CH8_TAG_ERROR:-1;
    if(s[1]!='0'||s[2]<'1'||s[2]>'3'||s[3]!=']')return CH8_TAG_ERROR;
    return s[2]-'0';
}
static unsigned take_change(){
#if defined(__GNUC__)
    if(!ch8_voice_pending)return 0;
#endif
    return ch8_voice_pending();
}
// A confirmed Han character fixes the cap at 78 for this window,
// irrespective of later language. At most one more complete scalar
// is needed for punctuation, token adjacency and split retries.
// Chunk::scan still validates the complete UTF-8 slice.
static bool han_prefix(const char* s,size_t n){
    const auto* p=reinterpret_cast<const unsigned char*>(s);
    for(size_t i=0;i<n;++i){
        if((p[i]>=0xe5 && p[i]<=0xe9) ||
           (p[i]==0xe4 && i+1<n && p[i+1]>=0xb8))return true;
    }
    return false;
}
// A turn already contains both natural release and onset frames.
static int turn_extension(unsigned mark,unsigned pause){
    if(pause<=5 || pause>10)return 0;
    // Extra percentage over p5 in ControlProfile::pause_scale.
    static constexpr unsigned char extra[]={30,65,105,150,200};
    int base=0;
    switch(mark){
    case '\r':case '\n':base=24;break;
    case '.':case 0x3002:case '!':case '?':base=20;break;
    case ',':case ';':case ':':case 0x2026:base=12;break;
    case 0x3001:base=7;break;
    default:return 0;
    }
    return (base*extra[pause-6]+50)/100;
}
struct MemorySource {
    const char* ptr;
    size_t left;
    static int read(void* arg,char* dst,size_t cap){
        auto& s=*static_cast<MemorySource*>(arg);
        const size_t n=s.left<cap?s.left:cap;
        for(size_t i=0;i<n;i++)dst[i]=s.ptr[i];
        s.ptr+=n;s.left-=n;
        return int(n);
    }
};
}

int ch8_validate_tags(const char* text,size_t size){
    if(!text)return -1;
    bool tagged=false,heard=false,pending=false;
    size_t at=0;
    while(at<size){
        size_t end=at,width=4;
        int tag=0;
        for(;end<size;++end){
            if((unsigned char)text[end]==0xe3 && ch8_cn_role(text+end,size-end)){
                width=CH8_CN_TAG_BYTES;break;
            }
            if(text[end]!='[')continue;
            tag=tag_at(text+end,size-end,true);
            if(tag<0)return CH8_TAG_ERROR;
            if(tag)break;
        }
        while(at<end){
            Chunk c;
            const int rc=c.scan(text+at,end-at);
            if(rc<0)return rc;
            if(!c.quiet(c.count)){heard=true;pending=false;}
            at+=c.end[c.count-1];
        }
        if(at<size){
            if(tag>=param_tag){
                width=size_t(tag-param_tag);
                pending=width!=3; // [r] can close a spoken line.
            }else{
                if(tagged&&!heard)return CH8_TAG_ERROR;
                tagged=true;heard=false;
            }
            at+=width;
        }
    }
    return pending?CH8_TAG_ERROR:(heard?0:(tagged?CH8_TAG_ERROR:-5));
}

int ch8_say_utf8(const Ch8Voice* v,const char* text,size_t size,int style,
                 void* scratch,size_t bytes,Ch8PcmSink output,void* user,Ch8Utterance* stat){
    // Reject invalid inline syntax before admitting any of a complete line.
    const int rc=ch8_validate_tags(text,size);
    if(rc){if(stat)*stat={};return rc;}
    MemorySource source{text,size};
    return ch8_say_source(v,MemorySource::read,&source,style,scratch,bytes,output,user,stat);
}

int ch8_say_source(const Ch8Voice* v,Ch8Read read,void* context,int style,
                   void* scratch,size_t bytes,Ch8PcmSink output,void* user,Ch8Utterance* stat){
    Ch8Utterance local={};
    Ch8Utterance& run=stat?*stat:local;run={};
#if CH8_TRI_LIVE
    ch8_voice_reset();
#endif
    if(!read||!v||!v->acoustic||!v->vocoder||!v->lexicon||!scratch||!output||
       (uintptr_t(scratch)&7)||(uintptr_t(v->acoustic)&3)||(uintptr_t(v->vocoder)&3)||
       style<0||style>3||bytes<ch8_voice_bytes())return -1;
    lt_ctrl_begin(style);
    Byte* scan=(Byte*)scratch+CH8_PLAN_MAX;
    Byte* temp=scan+scan_bytes;
    const size_t room=bytes-CH8_PLAN_MAX-scan_bytes;
    // General scan sees through CR/LF, 143 code points or EOF. At 143 code
    // points both caps (78 and 142) are already exceeded, so the value
    // of Chunk::missing at that exact boundary cannot alter cut().
    constexpr size_t ahead=143;
    char window[4*ahead];
    size_t have=0;
    bool eof=false,at_start=true,pending_control=false;
    unsigned explicit_id=0;
    int gap_frames=0;
    TriTerms terms(read,context);
#ifdef CH8_C3_STAGED
    // Begin only on the first non-quiet plan. Each successful stage_plan
    // drains its own P8, so early input errors cannot strand earlier PCM.
    constexpr auto synth=ch8_stage_plan;
#else
    constexpr auto synth=ch8_stream;
#endif
    for(;;){
        // A new lead byte proves the previous character is complete.
        // scan() itself validates byte sequences and Unicode scalar values.
        size_t checked=0,leads=0,span=0;
        size_t limit=79;
        bool ready=false;
        int tag=0;
        for(;;){
            while(checked<have){
                const Byte b=Byte(window[checked]);
                if((b&192)!=128 && leads==limit){
                    if(limit==ahead){ready=true;break;}
                    if(han_prefix(window,checked)){
                        span=checked;ready=true;break;
                    }
                    limit=ahead;
                }
                if(b=='['){
                    tag=tag_at(window+checked,have-checked,eof);
                    if(tag==-1)break; // retain prefix across arbitrary reads
                    if(tag<0)return CH8_TAG_ERROR;
                    if(tag){ready=true;break;}
                }
                if((b&192)!=128)++leads;
                ++checked;
                if(b=='\r'||b=='\n'){ready=true;break;}
            }
            if(ready||eof||have==sizeof(window))break;
            const size_t cap=sizeof(window)-have;
            const int got=terms.read(window+have,cap);
            run.consumed=terms.consumed();
            if(got<0||size_t(got)>cap)return CH8_READ_ERROR;
            if(!got)eof=true;
            else have+=size_t(got);
        }
        if(!have){
            if(explicit_id||pending_control)return CH8_TAG_ERROR;
            break;
        }
        if(tag>0&&!checked){
            size_t width=4;
            if(tag>=param_tag){
                // Previous PCM has been committed. Merge with the latest
                // settings, including any controls received during synthesis.
                width=size_t(tag-param_tag);
                lt_control_t next=lt_ctrl_current;
                if(lt_ctrl_parse(window,width,true,&next)!=int(width))return CH8_TAG_ERROR;
                lt_ctrl_apply(&next);
                pending_control=width!=3;
            }else{
                if(explicit_id)return CH8_TAG_ERROR;
                explicit_id=unsigned(tag);
            }
            at_start=true;
            have-=width;
            for(size_t i=0;i<have;i++)window[i]=window[i+width];
            continue;
        }
        if(!span)span=tag>0?checked:have;
        // Trim whitespace at turn boundaries. Preserve interior pauses
        // and keep the next tag out of the current turn's chunk count.
        if(at_start){
            size_t skip=0;
            while(skip<span&&space(Byte(window[skip])))++skip;
            if(skip){
                have-=skip;
                for(size_t i=0;i<have;i++)window[i]=window[i+skip];
                continue;
            }
            at_start=false;
        }
        // Keep scan results across split retries. After the last successful
        // plan, synth() reclaims this region. Nested LIVE validation uses
        // its own Chunk and must never touch the active decoder's arena.
        Chunk& c=*new(scan)Chunk;
        int cap=c.scan(window,span);
        if(cap<0)return cap;
        size_t length=0;
        for(;;){
            int points=c.cut(cap);
            if(points<=0)return -4;
            length=c.end[points-1];
            int end=points;
            while(end && space(c.cp[end-1]) && c.cp[end-1]!='\n' && c.cp[end-1]!='\r')--end;
            const unsigned mark=end?c.cp[end-1]:0;
            if(c.quiet(points)){
                // Collapse CRLF, repeated blank lines and nearby punctuation.
                if(run.chunks){
                    const int n=turn_extension(mark,lt_ctrl_current.p);
                    if(n>gap_frames)gap_frames=n;
                }
                break;
            }
            size_t plan_len=length;
            if((tag>0&&length==span)||(eof&&length==have)||
               window[length-1]=='\r'||window[length-1]=='\n'){
                while(plan_len&&space(Byte(window[plan_len-1])))--plan_len;
            }
            Ch8TextStat meta={};
            int num=ch8_text_plan(v->lexicon,v->lexicon_size,window,plan_len,lt_ctrl_base_style(lt_ctrl_current.m),
                                  temp,room,scratch,CH8_PLAN_MAX,&meta);
            if(num==-4&&points>1){cap=points/2;continue;}
            if(num<0)return num;
            // Emit complete hops only between successful nonempty plans.
            // Never append silence at EOF or touch either waveform's edges.
            if(gap_frames){
                static const int16_t quiet[200]={};
#ifdef CH8_C3_FLOW
                ch8_flow_stage(0,gap_frames);
#endif
                int hop=0;
                for(;hop<gap_frames;++hop){
                    if(output(user,quiet,200))break;
                    run.samples+=200;
                }
#ifdef CH8_C3_FLOW
                ch8_flow_stage(1,gap_frames);
#endif
                if(hop<gap_frames)return -15;
            }
            // Prior plans have drained their vocoder state into the same
            // playback ring. An explicit next role supersedes a live change.
            const unsigned change=take_change();
            const unsigned id=explicit_id?explicit_id:change;
            if(id&&ch8_voice_select(id)!=0)return CH8_TAG_ERROR;
#if CH8_TRI_LIVE
            ch8_voice_context(v->lexicon,v->lexicon_size,window,plan_len,unsigned(run.samples),
                              explicit_id?0:change);
#endif
            explicit_id=0;
            pending_control=false;
            // A P8 plan is the native vocoder reset boundary. A serial
            // packet, a language span and a decoder batch are not.
#ifdef CH8_C3_STAGED
            if(!run.chunks)ch8_stage_begin();
#endif
#ifdef CH8_C3_FLOW
            // Total phones in this P8, including all later language spans.
            // Report before synthesis reuses the plan buffer for projections.
            // Bit 9 records a known end of input. A future chunk or role
            // cannot hide an expensive encoder behind this final plan.
            // Bits 10..13 carry the speed increment for the prefill policy.
            const int speed=lt_ctrl_current.s;
            ch8_flow_stage(8,meta.phones | ((eof && length==have) ? 512 : 0) |
                               ((speed>15?speed-15:0)<<10));
#endif
            int result=synth(v->acoustic,v->acoustic_size,v->vocoder,v->vocoder_size,
                                  scratch,size_t(num),scratch,bytes,output,user);
#if CH8_TRI_LIVE
            ch8_voice_context(nullptr,0,nullptr,0,0,0);
#endif
            if(result<0)return result-10;
            gap_frames=turn_extension(mark,lt_ctrl_current.p);
            run.samples+=result;run.chunks++;run.phones+=meta.phones;
            run.parts+=meta.parts;run.spelled+=meta.spelled;
            break;
        }
        have-=length;
        for(size_t i=0;i<have;i++)window[i]=window[i+length];
    }
#ifdef CH8_C3_STAGED
    if(run.chunks)return ch8_stage_end();
#endif
    return run.chunks?0:-5;
}
