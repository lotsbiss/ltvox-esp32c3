// A new panel will not be requested until wide_step() or the next encoder.
// Use those 13,824 bytes for the head output and three rendering tables.
// Both regions must stay valid if the sink blocks while consuming the PCM.
static_assert(sizeof(RenderTables)+sizeof(FlowHead)<=C3_WORK_OFFSET);
static_assert(sizeof(RenderTables)%alignof(FlowHead)==0);
void flow_keep_head(int tm,int nw){
    const int start=tm-10;
    const int rows=imin(nw,aw.total-start)-imax(0,-start);
    auto& src=Wide::active();
    stage.head=new(ch8_voc_buf+sizeof(RenderTables)) FlowHead;
    for(int i=0;i<rows;++i)
        for(int j=0;j<39;++j)stage.head->y[i][j]=src.y[i][j];
}
__attribute__((noinline)) bool flow_emit(bool last){
    const int n=stage.count-int(!last);
    if(n<=0 || n>VocScratch::WIDE_ROWS)return false;
    const int before=vs.time;
    const int64_t start=esp_timer_get_time();
    ch8_flow_stage(0,n);
    auto& scratch=*new(shared) VocScratch;
    // Preserve the original pointers when the next acoustic pass reuses
    // the table area for weights. The acoustic recurrence remains in aw.
    VocModel local=v;
    (new(ch8_voc_buf) RenderTables)->fill(local);
    Frame* f=stage.bank->f;
    bool ok=scratch.run_flow(local,vs,f,n,last,write,user);
    bind_panel(ch8_voc_buf,C3_WORK_OFFSET);
    acoustic_phase();
    ch8_flow_stage(1,n);
    stage.vocoder+=esp_timer_get_time()-start;
    if(!ok || vs.time!=before+n)return false;
    if(!last){
        f[0]=f[n];
        f[1]=f[n+1];
    }
    stage.count=int(!last);
    if(last || vs.time>=16)stage.primed=true;
    return true;
}
bool flow_feed(const Frame& f){
    if(stage.count>VocScratch::WIDE_ROWS)return false;
    stage.bank->f[++stage.count]=f;
    // Split the initial 16 frames once. Subsequent 32-frame batches
    // reach the same prefill boundaries as a single 16-frame startup.
    int target=VocScratch::WIDE_ROWS;
    if(!stage.primed)target=vs.time?16-vs.time:CH8_FLOW_FIRST_VOC;
    // A costly encoder at a later P8 boundary may starve the consumer.
    // Return four frames early and keep the next full batch aligned.
    else if(stage.boundary && vs.time<VocScratch::WIDE_ROWS)
        target=vs.time?VocScratch::WIDE_ROWS-vs.time:4;
    return stage.count<=target || flow_emit(false);
}
