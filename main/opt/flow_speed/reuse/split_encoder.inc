// A 256-phone spelling can occupy the encoder for longer than one PCM
// ring. Split only the compute schedule. All four convolutions see the
// same neighbors as a full pass. The layers have right contexts 1,2,3,1.
// At a split K their outputs end at K+6, K+4, K+1 and K respectively.
// Only the g normalized rows to the left of each frontier must persist.
struct PartState {
    Row<144> left[7];
    int split,ready_until;
    bool clock;
};
static inline PartState continuation; // one active synthesis per device
struct TileCarry {
    Row<144> row[6];
    static void* operator new(size_t,void* p)noexcept{return p;}
};
struct HeadRows {
    Row<144> row[4];
    static void* operator new(size_t,void* p)noexcept{return p;}
};
static_assert(3*128*PANEL+sizeof(TileCarry)<=C3_WORK_OFFSET);
static_assert(sizeof(HeadRows)+sizeof(HeadTile)+sizeof(AcousticTemp)<=C3_FLOW_SCRATCH);

// For a voice change, the original timing stays valid. Rows before
// 'first' can be discarded except for the seven-phone receptive field.
__attribute__((noinline)) void encode_range(int first,int end,bool resume){
    auto& state=continuation;
    auto& s=Wide::acquire();
    zero.clear(144);
    constexpr int panel_bytes=3*128*PANEL;
    bind_panel(ch8_voc_buf,panel_bytes);
    auto* carry=new(ch8_voc_buf+panel_bytes) TileCarry;
    int depth=7,off=0;
    for(const auto& layer:net->enc){
        const int g=layer.gap;
        depth-=g;
        const int lo=resume?first+depth:imax(0,first-depth);
        const int hi=end<count?end+depth:count;
        if(g<1 || g>3 || depth<0 || layer.norm.n!=128 || layer.up.o!=144 || hi>count)__builtin_trap();
        for(int base=lo;base<hi;base+=32){
            const int n=imin(32,hi-base);
            auto* normed=s.start_norm();
            int j=0;
            if(base!=lo){
                for(;j<2*g;++j)normed[j]=carry->row[j];
            }else if(resume){
                for(;j<g;++j)normed[j]=state.left[off+j];
            }
            for(;j<n+2*g;++j){
                const int pos=base+j-g;
                if(pos<0 || pos>=count)normed[j]=zero;
                else normalize(layer.norm,seq[pos].state,normed[j]);
            }
            if(base+n<hi){
                for(int k=0;k<2*g;++k)carry->row[k]=normed[n+k];
            }else if(end<count){
                for(int k=0;k<g;++k)state.left[off+k]=normed[n+k];
            }
            s.partial_residual(layer,n);
            for(int k=0;k<n;++k){
                auto& x=seq[base+k].state;
                batch_add24(s.row(k),x.view(),128);
                x.pack(s.row(k),128);
            }
        }
        off+=g;
    }
    bind_panel(ch8_voc_buf,C3_WORK_OFFSET);
    // Head evaluation uses disposable Wide bytes. Decoder convolution
    // history and the current PCM lookahead must survive the second pass.
    auto& rows=(new(ch8_wide_buf) HeadRows)->row;
    int i=first;
    for(;i+4<=end;i+=4)encode4(i,rows);
    for(;i<end;++i)encode_one(i,rows[0]);
}

__attribute__((noinline)) void encode_one(int i,Row<144>& tmp){
    const auto& m=*net;
    auto& token=seq[i];
    normalize(m.encnorm,token.state,tmp);
    evaluate(m.dur0,m.dur2,tmp.view(),&token.time.ld);
    evaluate(m.style0,m.style2,tmp.view(),work->tmp);
    work->temp.pack(work->tmp,3);m.mix.apply(work->tmp,work->temp.view());
    for(int k=0;k<m.width;++k)work->vec[k]+=mul(work->tmp[k],0.4_q);
    token.state.pack(work->vec,m.width);
}

// Only complete words/phrases may reach the decoder before the rest of
// the timing pass. Always compute durations with the full word count.
__attribute__((noinline)) bool prepare_long(){
    int boundary=120;
    if(en){
        while(boundary>74 && !seq[boundary-1][65])--boundary;
    }else{
        while(boundary>74 && seq[boundary-1].id!=3)--boundary;
    }
    if(boundary<=74){encode();return schedule();}
    encode_range(0,120,false);
    for(int i=120;i<count;++i)seq[i].time.ld=0;
    if(!schedule())return false;
    continuation.split=120;
    continuation.clock=true;
    continuation.ready_until=seq[boundary].time.start;
    return true;
}
// Only the initial span. Preserve the existing seven-row lookahead;
// finish before the second decoder tile, when at most one hop is generated.
bool startup_split()const{
    return continuation.split && continuation.clock && count<156;
}
__attribute__((noinline)) bool prepare_startup(){
    if(count>=28 && count<156){
        // A Chinese accent sees the complete clause. English timing uses
        // the complete word as well as the original global word count.
        int boundary=9;
        const int limit=imin(48,count-14);
        while(boundary<=limit && !(en?bool(seq[boundary-1][65]):seq[boundary-1].id==3))
            ++boundary;
        if(boundary<=limit){
            const int cut=(boundary+3)&~3;
            encode_range(0,cut,false);
            for(int j=cut;j<count;++j)seq[j].time.ld=0;
            if(!schedule())return false;
            continuation.split=cut;
            continuation.clock=true;
            continuation.ready_until=seq[boundary].time.start;
            return true;
        }
    }
    return prepare();
}
bool finish_encoder(int& frames,int origin){
    auto& c=continuation;
    encode_range(c.split,count,true);
    c.split=0;
    if(c.clock){
        if(!schedule())return false;
        frames=total;
    }
    total=frames-origin;
    return true;
}
__attribute__((noinline)) void revoice(int first){
    auto& c=continuation;
    c.split=0;
    if(first==0 && count<=144){encode();return;}
    if(count-first>144){
        c.split=first+112;
        c.clock=false;
        c.ready_until=seq[c.split].time.start;
    }
    encode_range(first,c.split?c.split:count,false);
}
