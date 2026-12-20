// Include at the end of live8.cpp to share the actual Chunk scanner, cut
// rules and quiet-span handling of the U16 text frontend.
#include "flow_text.h"
int ch8_say_source(const Ch8Voice* v,Ch8Read read,void* context,int style,
                   void* scratch,size_t bytes,Ch8PcmSink output,void* user,Ch8Utterance* stat){
    Ch8Utterance local={};
    Ch8Utterance& run=stat?*stat:local;run={};
    if(!read||!v||!v->acoustic||!v->vocoder||!v->lexicon||!scratch||!output||
       (uintptr_t(scratch)&7)||(uintptr_t(v->acoustic)&3)||(uintptr_t(v->vocoder)&3)||
       style<0||style>3||bytes<ch8_voice_bytes())return -1;
    Byte* temp=(Byte*)scratch+CH8_PLAN_MAX;
    const size_t room=bytes-CH8_PLAN_MAX;
    // scan() sees through CR/LF, 143 code points or EOF. At 143 code
    // points both caps (78 and 142) are already exceeded, so the value
    // of Chunk::missing at that exact boundary cannot alter cut().
    constexpr size_t ahead=143;
    char window[4*ahead];
    size_t have=0;
    bool eof=false;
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
        size_t checked=0,leads=0;
        bool ready=false;
        while(!eof&&have<sizeof(window)){
            while(checked<have){
                Byte b=Byte(window[checked++]);
                if(b=='\r'||b=='\n'||((b&192)!=128&&++leads>ahead)){
                    ready=true;break;
                }
            }
            if(ready)break;
            const size_t cap=sizeof(window)-have;
            const int got=read(context,window+have,cap);
            if(got<0||size_t(got)>cap)return CH8_READ_ERROR;
            if(!got)eof=true;
            else have+=size_t(got);
        }
        if(!have)break;
        Chunk c;
        int cap=c.scan(window,have);
        if(cap<0)return cap;
        size_t length=0;
        for(;;){
            int points=c.cut(cap);
            if(points<=0)return -4;
            length=c.end[points-1];
            if(length>SIZE_MAX-run.consumed)return CH8_READ_ERROR;
            if(c.quiet(points))break;
            Ch8TextStat meta={};
            int num=ch8_text_plan(v->lexicon,v->lexicon_size,window,length,style,
                                  temp,room,scratch,CH8_PLAN_MAX,&meta);
            if(num==-4&&points>1){cap=points/2;continue;}
            if(num<0)return num;
            // A P8 plan is the native vocoder reset boundary. A serial
            // packet, a language span and a decoder batch are not.
#ifdef CH8_C3_STAGED
            if(!run.chunks)ch8_stage_begin();
#endif
            int result=synth(v->acoustic,v->acoustic_size,v->vocoder,v->vocoder_size,
                                  scratch,size_t(num),scratch,bytes,output,user);
            if(result<0)return result-10;
            run.samples+=result;run.chunks++;run.phones+=meta.phones;
            run.parts+=meta.parts;run.spelled+=meta.spelled;
            break;
        }
        run.consumed+=length;
        have-=length;
        for(size_t i=0;i<have;i++)window[i]=window[i+length];
    }
#ifdef CH8_C3_STAGED
    if(run.chunks)return ch8_stage_end();
#endif
    return run.chunks?0:-5;
}
