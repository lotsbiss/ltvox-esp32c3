// Streaming frontend. All inference state belongs to the single main task.
// The consumer sees only completed PCM16 through audio_stream_push().
#include <stdlib.h>

enum { LINE_BYTES=4096, BLOCK=3200, PULL_MAX=96,
       START_SCAN=8*PULL_MAX };
#if LTVOX_PDM
enum { MAX_LEAD_MS=1600, RING_SAMPLES=SAMPLE_HZ*MAX_LEAD_MS/1000 };
_Static_assert(RING_SAMPLES%LTVOX_FRAME_SAMPLES==0 && RING_SAMPLES>=(int)BLOCK,
               "PDM ring must fit complete synthesis hops and /tone");
#else
enum { MAX_LEAD_MS=2400, RING_SAMPLES=41600 };
_Static_assert(RING_SAMPLES % BLOCK == 0, "capture ranges must not straddle ring end");
#endif
static int16_t *ring;
static char line[LINE_BYTES+1];
static uint32_t lead_override;
static struct {
    int64_t start,first,voc_start,voc_us;
    uint32_t count,crc,lead;
    bool play,armed,short_line,dense,final_plan;
    uint8_t turn_lead,fast_steps;
    bool short_follow;
    unsigned spans,parts,phones;
    uint32_t horizon;
    esp_err_t result;
} job;

static void poll_source(void);
#include "tri_queue.inc"

// A fully available modest Mandarin turn can replenish the audio ring
// before a later expensive encoder. Check both turns, never request more
// data or count numbers and abbreviations as short Mandarin syllables.
static bool short_follow(const char *text,unsigned length)
{
    if(!length || length>=START_SCAN)return false;
    unsigned turns=0,han=0;
    for(unsigned i=0;i<length;){
        unsigned width=voice_width(text+i,length-i);
        if(width){
            if(++turns==3)break;
            han=0;
            i+=width;
            continue;
        }
        if(!han && (width=control_width(text+i,length-i))!=0){
            i+=width;
            continue;
        }
        const unsigned char c=(unsigned char)*(text+i);
        if(c==' ' || c=='\t'){++i;continue;}
        if(!turns || length-i<3)return false;
        if(c>=0xe4 && c<=0xe9){
            if(++han>24)return false;
        }else{
            const unsigned char b=(unsigned char)text[i+1],z=(unsigned char)text[i+2];
            if(!(c==0xe3 && b==0x80 && (z==0x81 || z==0x82)) &&
               !(c==0xef && b==0xbc && (z==0x8c || z==0x81 || z==0x9f)))return false;
        }
        i+=3;
    }
    return turns>=2 && han>=12;
}

// A complete script of short, explicitly tagged turns is different
// from a short greeting with an unknown continuation. Never pull another
// packet to make this decision. Match the 600/900 ms append budgets.
static uint8_t turn_reserve(const char *text,unsigned length)
{
    if(!length || length>=START_SCAN)return 0;
    for(unsigned width;(width=control_width(text,length))!=0;){
        length-=width;
        text+=width;
    }
    if(!voice_width(text,length))return 0;
    unsigned turns=0,letters=0,bytes=0;
    uint8_t lead=48;
    for(unsigned i=0;i<length;++i){
        const unsigned width=voice_width(text+i,length-i);
        if(width){
            ++turns;
            i+=width-1;
            letters=bytes=0;
            continue;
        }
        unsigned control=control_width(text+i,length-i);
        if(control){
            i+=control-1;
            continue;
        }
        const unsigned char c=(unsigned char)text[i];
        if(c>='0' && c<='9')return 0;
        letters+=ascii_letter(c);
        if(++bytes>36 || letters>(turns==1?12u:8u))return 0;
        if(bytes>24 || letters>4)lead=72;
    }
    return turns>1 ? lead : 0;
}

static void arm_when_ready(bool encoded, int rendering);

static void stage_event(int kind, int n)
{
    if(kind==0) job.voc_start=esp_timer_get_time();
    if(kind==1) job.voc_us+=esp_timer_get_time()-job.voc_start;
    if(!job.armed && job.play && !lead_override){
        if(kind==8){
            job.phones=(unsigned)n&511u;
            job.final_plan=(n&512)!=0;
            // Captured by the frontend at the actual scheduling boundary.
            job.fast_steps=(uint8_t)(((unsigned)n>>10)&15u);
        }
        if(kind==2){
            job.parts=n;
            // A second language may hide 200+ phones behind a short
            // greeting. Reserve the long lead before the first PCM.
            if(n>1 && job.phones>=100)job.dense=true;
        }
        if(kind==7){
            ++job.spans;
            job.horizon=job.count/LTVOX_FRAME_SAMPLES+(unsigned)n;
            if(job.spans>1 && n>=100 && job.count>=45*LTVOX_FRAME_SAMPLES)
                arm_when_ready(true,0);
        }
        if(kind==0 && job.short_line && job.horizon<=64 && job.parts==1 && job.spans==1)
            arm_when_ready(false,n);
    }
}

// Single outstanding request, less than one UART FIFO. While decoding,
// opportunistically fill the same RAM that normally holds a console line.
typedef struct {
    uint32_t left, rd, avail, in_flight, total;
    bool scanned;
} Input;
static Input *source;
static void poll_source(void)
{
    Input *q=source;
    if(!q){poll_live();return;}
    uint8_t c;
    while(q->in_flight && esp_rom_output_rx_one_char(&c)==0){
        line[(q->rd+q->avail)%LINE_BYTES]=(char)c;
        ++q->avail;
        --q->in_flight;
    }
    // Examine only the already-received prefix before the first wrap.
    // Do not fetch extra bytes or change the frontend's text boundaries.
    unsigned prefix=q->total<START_SCAN?q->total:START_SCAN;
    if(!q->scanned && q->total && q->total-q->left-q->in_flight>=prefix){
        q->scanned=true;
        if(job.play && !job.armed && spelling_budget(line,prefix)==JOIN_DENSE)
            job.dense=true;
        else if(job.play && !job.armed)
            job.turn_lead=turn_reserve(line,prefix);
        if(job.play && !job.armed && !job.dense)
            job.short_follow=short_follow(line,prefix);
    }
    if(!q->in_flight && !q->left){
        // Every byte requested by PULL has arrived. None of those bytes
        // can now be misinterpreted as a standalone voice command.
        live_begin();
        poll_live();
    }
    if(!q->in_flight && q->left && q->avail<=LINE_BYTES-PULL_MAX){
        unsigned ask=q->left<PULL_MAX?q->left:PULL_MAX;
        q->left-=ask;
        q->in_flight=ask;
        printf("PULL %u\n",ask);
        fflush(stdout);
    }
}
static int read_source(void *arg, char *dst, size_t cap)
{
    Input *q=arg;
    int64_t deadline=esp_timer_get_time()+5000000;
    do {
        poll_source();
        if(q->avail){
            size_t n=LINE_BYTES-q->rd;
            if(n>q->avail)n=q->avail;
            if(n>cap)n=cap;
            memcpy(dst,line+q->rd,n);
            q->rd=(q->rd+n)%LINE_BYTES;
            q->avail-=n;
            return (int)n;
        }
        if(!q->left && !q->in_flight)return 0;
        vTaskDelay(1);
    } while(esp_timer_get_time()<deadline);
    return -1;
}


// Keep the audio driver's fallback high. The synthesis task can start the
// same stream sooner once enough PCM and an encoded continuation exist.
// No retiming, duplicated samples or extra silence to cover the next pass.
static void arm_when_ready(bool encoded, int rendering)
{
    if(job.result!=ESP_OK)return;
    uint32_t target;
#if LTVOX_SIMD
    // Use the measured single-core budget only once the encoder has
    // reported a horizon. Keep full reserves for queued live commands
    // and when an outstanding input packet could starve the producer.
    if(job.spans && ltvox_kernel(-1) && ltvox_packed(-1) &&
       !live.queued && !live.pending && !live.claimed &&
       (!source || (!source->left && !source->in_flight) ||
        (source->scanned && source->avail>=4*PULL_MAX))){
        const unsigned frames=(job.dense || job.parts>1 || job.horizon<48)?20:12;
        if(job.count>=frames*LTVOX_FRAME_SAMPLES){
            job.result=audio_stream_arm();
            if(job.result==ESP_OK){job.armed=true;job.lead=job.count;}
            return;
        }
    }
#endif
    if(job.dense){
#if LTVOX_PDM
        // Once a single long span has been encoded it can build up
        // reserve while playing. Keep the higher fallback for a dense
        // second language behind a greeting or a queued next line.
        if(job.parts!=1 || job.horizon<320 || live.queued || live.pending ||
           live.claimed || job.count<80*LTVOX_FRAME_SAMPLES)return;
#else
        return;
#endif
    }
    if(source && (source->left || source->in_flight) &&
       (!source->scanned || source->avail<4*PULL_MAX))return;
#if LTVOX_PDM
    // The next plan can cost more than a second of encoder time.
    // Enforce this floor before a queued acknowledgement can arm playback.
    // horizon is already in physical 12.5 ms hops at the active rate.
    // A faster greeting lasts fewer hops but its next encoder costs the
    // same. Preserve a floor and move the trigger toward the last batch.
    const unsigned greeting=job.fast_steps ? (job.phones<=77 ? 67u : 74u) : 80u;
    const bool mixed_lead=job.spans==1 && job.parts==2 &&
                          job.phones>=64 && job.phones<=82 &&
                          job.horizon>=greeting;
    const bool unknown_tail=!job.final_plan && !job.short_line && !job.dense;
    uint32_t reserve=0;
    if(unknown_tail && job.horizon<248 && !mixed_lead){
        if(job.spans==1 && job.parts!=1)return;
        if(job.fast_steps && job.short_follow && job.spans==1 &&
           job.parts==1 && job.horizon>=192)reserve=20;
        else if(job.turn_lead && job.spans>1 && job.phones<=48 &&
           !live.queued && !live.pending && !live.claimed)
            reserve=job.turn_lead;
        else if(job.horizon>=236)reserve=24;
        else if(job.horizon>=177)reserve=72;
        else if(job.horizon>=150)reserve=96;
        else if(job.horizon>=135)reserve=112;
        else return;
        if(job.count<reserve*LTVOX_FRAME_SAMPLES)return;
    }
#endif
    if(live.queued){
        // Allow for a short acknowledgement ahead of a costly spelling.
        // Revalidate the head separately at the actual join boundary.
        target=JOIN_MIN;
        for(unsigned i=0;i<live.queued;++i){
            unsigned need=join_guard(live.queue[(live.rd+i)%LIVE_DEPTH]);
            if(need>target)target=need;
        }
    }
    else if(live.pending || live.claimed)target=JOIN_GUARD;
#if LTVOX_PDM
    // One long span can refill while playing. Keep the original reserve
    // for shorter final spans so another line can still join the stream.
    else if(!job.dense && job.spans==1 && job.parts==1 && job.horizon>=248)
        target=20u*LTVOX_FRAME_SAMPLES;
    else if(reserve)
        target=reserve*LTVOX_FRAME_SAMPLES;
    // A small complete mixed-language plan cannot hide a long encoder.
    // With more input pending, require a longer greeting and more reserve.
    else if(!job.dense && job.final_plan && job.parts>=2 &&
            job.phones<=55 && job.horizon>=68)
        target=36u*LTVOX_FRAME_SAMPLES;
    else if(!job.dense && mixed_lead)
        target=(job.horizon<=72 ? 52u : job.horizon<80 ? 48u : 42u)*LTVOX_FRAME_SAMPLES;
#endif
    else if(job.phones>=100)target=64*LTVOX_FRAME_SAMPLES;
    else if(rendering && job.count>=16*LTVOX_FRAME_SAMPLES &&
            job.count/LTVOX_FRAME_SAMPLES+(unsigned)rendering+3>=job.horizon){
        // The short line's final acoustic block is ready. The vocoder
        // can run while the preceding 16 frames are already playing.
        target=job.count;
    }else if(encoded || job.horizon>=180){
        // 36 frames is above the tightest startup gap in a continuous
        // encoded span. Don't wait for its next vocoder batch if the
        // previous span has already supplied this much.
        target=(encoded || job.spans==1 ? 36u : 50u)*LTVOX_FRAME_SAMPLES;
    }else{
        // Avoid starting on a tiny introduction with a costly encoder
        // immediately following it. For short scripts, wait into span 2.
        target=(job.spans>1?72u:96u)*LTVOX_FRAME_SAMPLES;
    }
    if(job.count<target)return;
    job.result=audio_stream_arm();
    if(job.result==ESP_OK){
        job.armed=true;
        job.lead=job.count;
    }
}

static esp_err_t push_pcm(const int16_t *x, size_t n, void *ctx)
{
    if(n!=LTVOX_FRAME_SAMPLES || job.count>UINT32_MAX-LTVOX_FRAME_SAMPLES || job.result!=ESP_OK)return -1;
    if(!job.count)job.first=esp_timer_get_time()-job.start;
    job.crc=esp_rom_crc32_le(job.crc,(const uint8_t*)x,n*sizeof(*x));
    if(job.play){
        job.result=audio_stream_push(x,n);
        if(job.result!=ESP_OK)return -1;
    }
    job.count+=n;
    if(job.play && !job.armed){
        if(job.count>=job.lead)job.armed=true;
        else if(!lead_override && job.count>=12*LTVOX_FRAME_SAMPLES){
            arm_when_ready(false,0);
            if(job.result!=ESP_OK)return -1;
        }
    }
    // Drain short control messages every 50 ms of generated speech.
    if(job.count%(4*LTVOX_FRAME_SAMPLES)==0 && job.count%BLOCK!=0)poll_source();
    return ESP_OK;
}

static const ltvox_console_hooks_t console_hooks = {
    .poll = poll_source, .stage = stage_event,
    .voice_pending = console_voice_pending,
    .voice_can_switch = console_voice_can_switch,
    .voice_applied = console_voice_applied,
};

static void speak_flow(const char *text,uint32_t length,bool play)
{
    Input input={.left=length,.total=length};
    ltvox_stats_t stat={0};
    audio_stream_stats_t meter={0};
    memset(&job,0,sizeof(job));
    job.lead=lead_override ? lead_override : JOIN_DENSE;
    if(text){
        const char *body=text;
        unsigned voiced=0;
        for(unsigned left=length;left;){
            unsigned width=voice_width(body,left);
            voiced+=width;
            if(!width)width=control_width(body,left);
            if(!width)break;
            body+=width;
            left-=width;
        }
        job.short_line=length-(unsigned)(body-text)<=(voiced?20u:24u) &&
                       !strpbrk(body,"\r\n[") && !strstr(body,"【");
        job.dense=spelling_budget(text,length<START_SCAN?length:START_SCAN)==JOIN_DENSE;
        if(!job.dense){
            job.turn_lead=turn_reserve(text,length);
            job.short_follow=short_follow(text,length);
        }
    }
#if LTVOX_PDM
    if(play)audio_init();
#endif
    if(play && audio_stream_begin(ring,RING_SAMPLES,job.lead)!=ESP_OK){
        puts("REJECT audio busy");
        return;
    }
    job.play=play;
    hints=0;
    live.rendering=play;
    if(text)live_begin();
    job.start=esp_timer_get_time();
    int64_t ready=0,append_wait_us=0;
    uint64_t chunks=0;
    uint32_t min_before_tail=UINT32_MAX;
    int rc=0;
    for(;;){
        const uint32_t before=job.count;
        live.base=before;
        live.rendering=play;
        live.pending=0;
        source=text?NULL:&input;
        const ltvox_request_t request={
            .text=text, .bytes=text?length:0,
            .read=text?NULL:read_source, .source=source,
            .output=push_pcm, .voice=default_voice, .disable_prefetch=!prefetch,
        };
        esp_err_t result=ltvox_synthesize_live(&request,&stat,&console_hooks);
        source=NULL;
        hints+=stat.prefetches;
        rc=stat.engine_status;
        if(!rc && result!=ESP_OK)rc=-15;
        live.rendering=false;
        finish_claim();
        ready=esp_timer_get_time()-job.start;
        chunks+=stat.chunks;
        if(rc || stat.consumed!=length || stat.samples!=job.count-before){
            if(!rc)rc=-9;
            if(!before || rc<-8 || job.result!=ESP_OK)break;
            // A malformed addition cannot retract audio already delivered.
            printf("LIVE_REJECT rc=%d bytes=%u\n",rc,(unsigned)stat.consumed);
            fflush(stdout);
            rc=0;
        }
        if(!play)break;
        if(live.pending){
            printf("VOICE_DEFER %02u reason=already_rendered\n",live.pending);
            fflush(stdout);
            live.pending=0;
        }
        poll_live();
        min_before_tail=audio_stream_minimum();
        if(min_before_tail==UINT32_MAX)min_before_tail=audio_stream_queued();
        const int64_t wait_start=esp_timer_get_time();
        job.result=listen_for_append();
        if(job.result!=ESP_OK){rc=-15;break;}
        if(!join_current())break;
        append_wait_us+=esp_timer_get_time()-wait_start;
        dequeue_live();
        text=line;
        length=strlen(line);
        job.short_line=false;
        if(!job.armed){
            // count is cumulative. Geometry and spelling are per line.
            job.phones=job.parts=job.spans=job.horizon=0;
            job.final_plan=false;
            job.turn_lead=job.fast_steps=0;
            job.short_follow=false;
            job.dense=join_guard(text)==JOIN_DENSE;
        }
    }
    live.rendering=false;
    if(rc || !job.count){
        live.active=false;
        if(play)audio_stream_abort();
        // If an input request was outstanding, consume its remaining bytes
        // before accepting another line. Do not parse its payload as commands.
        if(!text && input.in_flight){
            int64_t limit=esp_timer_get_time()+500000;
            uint8_t c;
            while(input.in_flight && esp_timer_get_time()<limit){
                if(esp_rom_output_rx_one_char(&c)==0)--input.in_flight;
                else vTaskDelay(1);
            }
        }
        printf("REJECT rc=%d bytes=%u pcm=%" PRIu32 " driver=%s\n",rc,(unsigned)stat.consumed,
               job.count,esp_err_to_name(job.result));
        return;
    }
    if(play){
        if(!job.armed)job.lead=job.count;
        if(job.result==ESP_OK)job.result=audio_stream_end(&meter);
        else audio_stream_abort();
    }
    live.active=false;
    if(min_before_tail!=UINT32_MAX)meter.min_queued=min_before_tail;
    // Producer throttling is reported separately from compute + preemption.
    const int64_t busy=ready-meter.wait_us-append_wait_us;
    printf("PCM samples=%" PRIu32 " crc32=%08" PRIx32 " first_us=%" PRId64
           " synth_us=%" PRId64 " rtf_x1000=%" PRId64 " stack=%u chunks=%" PRIu64 "\n",
           job.count,job.crc,job.first,busy,busy*16/job.count,
           (unsigned)uxTaskGetStackHighWaterMark(NULL),chunks);
    printf("STAGES text_acoustic_us=%" PRId64 " vocoder_us=%" PRId64
           " frames=%" PRIu32 " preload=%u hints=%u\n",
           ready-append_wait_us-job.voc_us,job.voc_us-meter.wait_us,job.count/LTVOX_FRAME_SAMPLES,(unsigned)prefetch,hints);
    if(play){
        bool ok=job.result==ESP_OK && !meter.underrun_samples && meter.played==job.count;
        printf("PLAY %s samples=%" PRIu32 " elapsed_us=%" PRId64 " start_us=%" PRId64
               " ready_us=%" PRId64 " wait_us=%" PRId64 " min_queue=%" PRIu32
               " underrun=%" PRIu32 " prefill=%" PRIu32 " heap_min=%u result=%s"
               " timer_delta_us=%" PRId64 " append_wait_us=%" PRId64 "\n",
               ok?"ESP_OK":"FAILED",meter.played,meter.elapsed_us,meter.started_us-job.start,
               ready,meter.wait_us,meter.min_queued,meter.underrun_samples,job.lead,
               (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),
               esp_err_to_name(job.result),
               meter.elapsed_us-expected_elapsed_us(meter.played,meter.underrun_samples),append_wait_us);
    }
}

static void run_command(void)
{
    if(!strcmp(line,"/packed") || !strcmp(line,"/packed on") || !strcmp(line,"/packed off")){
        const int mode=!strcmp(line,"/packed")?-1:!strcmp(line,"/packed on");
        printf("PACKED %s\n",ltvox_packed(mode)?"on":"off");
        return;
    }
    if(!strcmp(line,"/kernel") || !strcmp(line,"/kernel scalar") ||
       !strcmp(line,"/kernel simd")){
        const int mode=!strcmp(line,"/kernel")?-1:!strcmp(line,"/kernel simd");
        int actual=ltvox_kernel(mode);
        printf("KERNEL %s\n",actual?"simd":"scalar");
        return;
    }
    if(!strcmp(line,"/ctrl")){control_status();return;}
    if(control_line(line))return;
    unsigned id=bare_voice(line);
    if(id){
        choose_voice(id);
    }else if(!strcmp(line,"/demo")){
        speak_flow(demo,strlen(demo),true);
    }else if(!strcmp(line,"/long")){
        static const char passage[]=
            "欢迎来到周末飞行小课堂！今天，我们来试飞这架小飞机。先看看左边的指示灯。绿灯亮了，我们就能出发啦！"
            "把机头对准风吹来的方向，拿稳机身，轻轻往前跑。看，它飞起来了！先别急着转弯。"
            "现在慢慢向左转，注意空速和高度。很好，保持机翼水平，稳稳地往前飞。";
        speak_flow(passage,strlen(passage),true);
    }else if(!strcmp(line,"/bench")){
        const bool prev=prefetch;
        for(unsigned i=0;i<6;++i){
            prefetch=((i^(i>>1))&1)!=0;
            printf("BENCH run=%u preload=%u\n",i+1,(unsigned)prefetch);
            printf("SAY %s\n",demo);
            speak_flow(demo,strlen(demo),false);
        }
        prefetch=prev;
    }else if(!strcmp(line,"/prefetch off")||!strcmp(line,"/prefetch on")){
        prefetch=!strcmp(line,"/prefetch on");
        printf("PREFETCH %s\n",prefetch?"on":"off");
    }else if(!strcmp(line,"/tone")){
        static const int16_t sine[]={0,1567,2896,3784,4096,3784,2896,1567,
                                    0,-1567,-2896,-3784,-4096,-3784,-2896,-1567};
        for(int i=0;i<BLOCK;++i)ring[i]=sine[i%16];
#if LTVOX_PDM
        audio_init();
#endif
        esp_err_t result=audio_play(ring,BLOCK);
        printf("PLAY %s samples=%d\n",esp_err_to_name(result),BLOCK);
        const uint32_t caps=MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT;
        printf("MEM heap_free=%u heap_min=%u largest=%u\n",
               (unsigned)heap_caps_get_free_size(caps),
               (unsigned)heap_caps_get_minimum_free_size(caps),
               (unsigned)heap_caps_get_largest_free_block(caps));
    }else if(!strcmp(line,"/lead auto")){
        lead_override=0;
        puts("PREFILL auto");
    }else if(!strncmp(line,"/read ",6) || !strncmp(line,"/test ",6) || !strncmp(line,"/lead ",6)){
        char *end;
        unsigned long n=strtoul(line+6,&end,10);
        if(line[6]<'0' || line[6]>'9' || *end || n==0 || n>16777216UL){puts("REJECT size");return;}
        if(line[1]!='l')speak_flow(NULL,(uint32_t)n,line[1]=='r');
        else if(n>=200 && n<=MAX_LEAD_MS && n%25==0){
            lead_override=n*(SAMPLE_HZ/1000);
            printf("PREFILL %lu ms\n",n);
        }else printf("REJECT lead range 200..%u ms, step 25\n",(unsigned)MAX_LEAD_MS);
    }else if(line[0]=='/')puts("REJECT unknown command");
    else speak_flow(line,strlen(line),true);
}

void app_main(void)
{
    const ltvox_config_t config={.memory=LTVOX_DEMO_MEMORY,.use_caller_task=true};
    ESP_ERROR_CHECK(ltvox_init(&config));
    ltvox_info_t info;
    ESP_ERROR_CHECK(ltvox_get_info(&info));
    const uint32_t internal = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
#if LTVOX_PSRAM_RING
    const uint32_t ring_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
#else
    const uint32_t ring_caps = internal;
#endif
    ring=heap_caps_aligned_alloc(16,RING_SAMPLES*sizeof(*ring),ring_caps);
    ESP_ERROR_CHECK(ring?ESP_OK:ESP_ERR_NO_MEM);
    printf("S3 cores=%d kernel=%d packed=%u\n",CONFIG_FREERTOS_NUMBER_OF_CORES,ltvox_kernel(-1),
           (unsigned)info.packed_bytes);
    printf("LTVOX S3 work=%u@%s ring=%u@%s tile_extra=%u sram_free=%u psram_free=%u simd=%u\n",
           (unsigned)info.workspace_bytes,info.workspace_in_psram?"PSRAM":"SRAM",
           (unsigned)(RING_SAMPLES*sizeof(*ring)),esp_ptr_external_ram(ring)?"PSRAM":"SRAM",
           (unsigned)info.extra_internal_bytes,(unsigned)heap_caps_get_free_size(internal),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),(unsigned)info.simd);
#if LTVOX_PDM
#if LTVOX_PDM_EXACT
    enum { exact=1,pdm=6144000 };
#else
    enum { exact=0,pdm=6153846 };
#endif
    printf("CHOTU U16 FLOW GPIO%d pdm=%d Hz PCM=%d Hz ring=%d heap=%u voices=3 exact=%d idle=zero-pcm\n",
           AUDIO_GPIO,pdm,SAMPLE_HZ,RING_SAMPLES,
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),exact);
#else
    audio_init();
    printf("CHOTU U16 FLOW GPIO%d pwm=%d Hz PCM=%d Hz ring=%d heap=%u voices=3\n",
           AUDIO_GPIO,PWM_HZ,SAMPLE_HZ,RING_SAMPLES,
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT));
#endif
    for(;;){
        if(live.queued){dequeue_live();speak_flow(line,strlen(line),true);continue;}
        puts("READY /demo /long /tone /bench /read N /test N /lead ms|auto /kernel /packed /prefetch on|off [01][02][03] or UTF-8 (4096 bytes) /ctrl m=6");
        fflush(stdout);
        // Preserve the prefix of a command that straddled audio EOS.
        size_t count=live.rx.n;
        bool invalid=live.rx.overflow;
        if(count)memcpy(line,live.rx.data,count);
        live.rx.n=0;
        live.rx.overflow=false;
        for(;;){
            uint8_t c;
            if(esp_rom_output_rx_one_char(&c)!=0){
                vTaskDelay(1);
                continue;
            }
            if(c=='\r'||c=='\n'){
                // Only LF terminates /read. Do not feed a CRLF trailer
                // into the first length-delimited UTF-8 payload.
                if(c=='\r' && count>=6 && (!memcmp(line,"/read ",6)||!memcmp(line,"/test ",6)))continue;
                if(invalid||count)break;
                continue;
            }
            if(!c || count==LINE_BYTES)invalid=true;
            else line[count++]=(char)c;
        }
        line[count]=0;
        if(invalid)puts("REJECT invalid or long line");
        else run_command();
    }
}
