// The 13,824-byte acoustic panel holds the spectral cache/renderer tables,
// the pending acoustic head rows, and the vocoder projection descriptors.
// The sink can block, so the pending rows and lookahead cannot be borrowed.
static constexpr size_t PROJ_OFFSET=sizeof(RenderTables)+sizeof(FlowHead);
static_assert(PROJ_OFFSET+sizeof(VocScratch::Projector)<=C3_WORK_OFFSET);
static_assert(sizeof(VocScratch::SpectralPanel)<=sizeof(RenderTables));
static_assert(sizeof(RenderTables)%alignof(FlowHead)==0);
static_assert(PROJ_OFFSET%alignof(VocScratch::Projector)==0);
void flow_keep_head(int tm,int nw){
    const int start=tm-10;
    const int rows=imin(nw,aw.total-start)-imax(0,-start);
    auto& src=Wide::active();
    stage.head=new(ch8_voc_buf+sizeof(RenderTables)) FlowHead;
    for(int i=0;i<rows;++i){
        #pragma GCC unroll 4
        for(int j=0;j<39;++j)stage.head->y[i][j]=src.row(i)[j];
    }
}
__attribute__((noinline)) bool flow_emit(bool last){
    const int n=stage.count-int(!last);
    if(n<=0 || n>VocScratch::WIDE_ROWS)return false;
    const int before=vs.time;
    const int64_t start=esp_timer_get_time();
    ch8_flow_stage(0,n);
    auto& w=*new(ch8_wide_buf) VocScratch::Wide;
    auto& proj=*new(ch8_voc_buf+PROJ_OFFSET) VocScratch::Projector;
    const int left=vs.time!=0;
    Frame* f=stage.bank->f;
    proj.encode(w,v,f+(1-left),left,left+n+int(!last),n);
    // The queue is now dead apart from these two frames. It shares the
    // tail of the arena with the rendering buffer and spectral plans.
    if(!last){proj.keep[0]=f[n];proj.keep[1]=f[n+1];}
    VocModel local=v;
    bool ok=VocScratch::render_flow(w,proj,shared,local,vs,n,write,user,
        [](VocModel& model){(new(ch8_voc_buf) RenderTables)->fill(model);});
    stage.bank=new(ch8_wide_buf+C3_FLOW_SCRATCH) FlowBank;
    if(!last){stage.bank->f[0]=proj.keep[0];stage.bank->f[1]=proj.keep[1];}
    bind_panel(ch8_voc_buf,C3_WORK_OFFSET);
    acoustic_phase();
    ch8_flow_stage(1,n);
    stage.vocoder+=esp_timer_get_time()-start;
    if(!ok || vs.time!=before+n)return false;
    stage.count=int(!last);
    if(last || vs.time>=stage.initial)stage.primed=true;
    return true;
}
bool flow_feed(const Frame& f){
    if(stage.count>VocScratch::WIDE_ROWS)return false;
    stage.bank->f[++stage.count]=f;
    // Keep one initial hop and one frame of lookahead, then fill the startup batch.
    int target=VocScratch::WIDE_ROWS;
    if(!stage.primed)target=vs.time?stage.initial-vs.time:CH8_FLOW_FIRST_VOC;
    // A costly encoder at a later P8 boundary may starve the consumer.
    // Return four frames early and keep the next full batch aligned.
    else if(stage.boundary && vs.time<VocScratch::WIDE_ROWS)
        target=vs.time?VocScratch::WIDE_ROWS-vs.time:4;
    return stage.count<=target || flow_emit(false);
}
