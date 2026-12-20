// One producer; the shared arenas are not reentrant. Exactly one frame
// before the next batch and one frame of look-ahead survive a normal emit.
struct FlowBank {
    Frame f[VocScratch::WIDE_ROWS+2];
    static void* operator new(size_t,void* p)noexcept{return p;}
};
struct FlowHead {
    I y[Wide::W][39];
    static void* operator new(size_t,void* p)noexcept{return p;}
};
static_assert(sizeof(Wide)<=C3_FLOW_SCRATCH);
static_assert(sizeof(VocScratch::Wide)<=C3_FLOW_SCRATCH);
static_assert(C3_FLOW_SCRATCH+sizeof(FlowBank)<=C3_WIDE_BYTES);
static_assert(C3_FLOW_SCRATCH%16==0 && C3_WORK_OFFSET%16==0);
static_assert(VocScratch::WIDE_ROWS==32);
struct Stage {
    FlowBank* bank;
    FlowHead* head;
    int count;
    bool primed,boundary;
    int64_t started,vocoder;
};
static Stage stage;
