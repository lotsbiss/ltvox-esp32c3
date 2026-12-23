// Included inside VocScratch. Keep 32 encoder rows and two spectral passes.
// The first 16 spectra overwrite the encoder only after both input groups are saved.
static constexpr int WIDE_ROWS=32, SPECTRAL_ROWS=16;
// Each stream row occupies whole 16-byte vectors. For the 36- and
// 120-byte inputs the final partial vector is zero-filled once, then
// reused for all output panels. Keep the scalar View ABI unchanged.
template<int N> struct VocRow {
    static constexpr int stride=(N+15)&~15;
    B x[stride];
    I scale,pad[3];
    void pack(const I* in,int k){
        I z,sum;
        pack32(in,k,x,scale,z,sum,false);
        if(k<stride)__builtin_memset(x+k,0,stride-k);
    }
    View view()const{return {x,scale,0,0};}
};
struct WideCore {
    I hidden[WIDE_ROWS][96],buf[WIDE_ROWS][128],in[(WIDE_ROWS+2)*40];
    VocRow<128> packed[WIDE_ROWS];
    static void* operator new(size_t,void* p)noexcept{return p;}
};
struct WideOut {
#ifdef CH8_C3_FLOW
    I corr[SPECTRAL_ROWS][384],env[SPECTRAL_ROWS][514];
#else
    I corr[SPECTRAL_ROWS-4][384],env[SPECTRAL_ROWS-4][514];
    QuadPlan<160> plan[SPECTRAL_ROWS/4];
#endif
    static void* operator new(size_t,void* p)noexcept{return p;}
};
struct Inputs {
    VocRow<96> head[SPECTRAL_ROWS];
    VocRow<36> basis[SPECTRAL_ROWS];
    static void* operator new(size_t,void* p)noexcept{return p;}
};
struct Wide {
    static_assert(WIDE_ROWS==2*SPECTRAL_ROWS && SPECTRAL_ROWS%4==0);
    Inputs first,second;
    I hz[WIDE_ROWS+1],voiced[WIDE_ROWS],pad[3];
    union {WideCore core; WideOut out;};
    static void* operator new(size_t,void* p)noexcept{return p;}
};
struct Projector {
    View src[WIDE_ROWS];
    I* dst[WIDE_ROWS];
#ifdef CH8_C3_FLOW
    Frame keep[2]; // last encoded frame and its lookahead
#endif
    static void* operator new(size_t,void* p)noexcept{return p;}

    __attribute__((noinline)) void finish_tail(const Affine& map,int i,int count,int j,int k,int n,const I* tmp,bool small){
        for(int r=0;r<4&&i+r<count;r++){
            auto* d=dst[i+r]+j;
            const I* a=tmp+r*PANEL;
            const I s=src[i+r].scale;
            if(!small)batch_finish24<1>(d,n,map.bias+j,map.scale+j,a,nullptr,nullptr,s,0,0);
            else if(k<=36)finish_single<3>(d,n,map.bias+j,map.scale+j,a,s);
            else finish_single<1>(d,n,map.bias+j,map.scale+j,a,s);
        }
    }

    // Keep the weight tile in internal RAM for every group of four frames.
    __attribute__((noinline,noclone)) void project(const Affine& map,int count){
        if(count==1 && !kernel_mode){map.apply(dst[0],src[0]);return;}
        const int k=map.n;
        preload_panel(map.w,k,imin(PANEL,map.o),1);
        U maxrow=0;
        for(int i=0;i<count;++i)maxrow|=U(src[i].scale);
        I tmp[4*PANEL];
        for(int j=0;j<map.o;j+=PANEL){
            const int n=imin(PANEL,map.o-j);
            const B* w=map.w+j*k;
#ifdef CH8_C3_PANEL_CACHE
            const B* packed=s3_pack(w,k,n,1,true);
            if(j+n<map.o)preload_panel(map.w+(j+n)*k,k,imin(PANEL,map.o-j-n),1);
#endif
            U maxw=0;
            for(int t=0;t<n;++t)maxw|=U(map.scale[j+t]);
            S3Finish post;
            const bool fast=post.prepare(map,j,n,k,maxrow,maxw);
            if(fast && packed && S3Finish::fused(k,maxrow)){
                for(int i=0;i<count;++i)post.linear(dst[i]+j,src[i],packed,(k+15)&~15,n);
                continue;
            }
            const bool small=maxrow<65536u && k<=160 && maxw<(k<=36?1u<<20:1u<<18);
            for(int i=0;i<count;i+=4){
                int span=imin(4,count-i);
                s3_rows(tmp,src+i,w,packed,k,n,span);
                if(fast){
                    for(int u=0;u<span;++u)
                        post.apply(dst[i+u]+j,tmp+u*PANEL,n,src[i+u].scale);
                    continue;
                }
                finish_tail(map,i,count,j,k,n,tmp,small);
            }
        }
    }
    __attribute__((noinline)) void encode(Wide& w,const VocModel& m,const Frame* frames,
                                           int start,int total,int count){
        auto& a=*new(&w.core) WideCore;
        auto& first=*new(&w.first) Inputs;
        for(int i=0;i<count+2;i++){
            const int t=start+i-1;
            I *row=a.in+i*40;
            if(t<0||t>=total){for(int c=0;c<40;c++)row[c]=0;}
            else input(m,frames[t],row);
            if(i>0)w.hz[i-1]=pitch(frames[imin(total-1,t)]);
            if(i>0 && i<=count){
                w.voiced[i-1]=(row[1]+ONE)/2;
                auto& rows=i<=SPECTRAL_ROWS?first:w.second;
                rows.basis[(i-1)%SPECTRAL_ROWS].pack(row+2,36);
            }
            // Overlapping three-frame windows share the same clipped values.
            // Keep the basis input unclipped, then clip the stem data once.
            #pragma GCC unroll 4
            for(int c=0;c<40;c++)row[c]=clip(row[c],-5_q,5_q);
        }
        for(int i=0;i<count;i++){
            a.packed[i].pack(a.in+40*i,120);
            src[i]=a.packed[i].view();dst[i]=a.hidden[i];
        }
        project(m.stem,count);
        for(const auto& b:m.block){
            for(int i=0;i<count;i++){
                for(int j=0;j<96;j++)a.buf[i][j]=a.hidden[i][j];
                b.norm.apply(a.buf[i]);
                a.packed[i].pack(a.buf[i],96);
                src[i]=a.packed[i].view();dst[i]=a.buf[i];
            }
            project(b.up,count);
            for(int i=0;i<count;i++){
#if LTVOX_SIMD
                if(kernel_mode){
                    auto& row=a.packed[i];
                    const I peak=ltvox_s3_silu(a.buf[i],128,S3Gates::center(),S3Gates::Edge);
                    row.scale=(peak+63)/127;
                    if(row.scale>4 && peak<=0x7fffffff-63){
                        const U inv=reciprocal34(U(row.scale));
                        if(q34hi(peak,inv)<=127)narrow32<false,false>(row.x,a.buf[i],128,inv,0);
                        else narrow32<false,true>(row.x,a.buf[i],128,inv,0);
                    }else row.pack(a.buf[i],128);
                }else
#endif
                {
                    silu24(a.buf[i],128);
                    a.packed[i].pack(a.buf[i],128);
                }
                src[i]=a.packed[i].view();
            }
            project(b.down,count);
            for(int i=0;i<count;i++)for(int j=0;j<96;j++)a.hidden[i][j]+=a.buf[i][j];
        }
        for(int i=0;i<count;i++){
            auto& rows=i<SPECTRAL_ROWS?first:w.second;
            m.norm.apply(a.hidden[i]);rows.head[i%SPECTRAL_ROWS].pack(a.hidden[i],96);
        }
    }
};
#ifdef CH8_C3_FLOW
// The dedicated SRAM weight panel stays separate from both passes.
// Once spectra are ready, the renderer owns the final 6192 bytes.
template<class Fill>
static bool render_flow(Wide& w,Projector& proj,void* work,VocModel& m,
                        VocState& s,int count,int (*write)(void*,const H*,int),
                        void* user,Fill fill){
    auto& out=*new(&w.out) WideOut;
    for(int at=0;at<count;at+=SPECTRAL_ROWS){
        const int span=imin(SPECTRAL_ROWS,count-at);
        auto& rows=at?w.second:w.first;

        for(int i=0;i<span;i++){
            proj.src[i]=rows.basis[i].view();
            proj.dst[i]=out.env[i];
        }
        proj.project(m.basis,span);
        for(int i=0;i<span;i++){
            proj.src[i]=rows.head[i].view();
            proj.dst[i]=out.corr[i];
        }
        proj.project(m.head,span);
        if(!at)fill(m);
        auto& r=*new(work) VocScratch;
        for(int i=0;i<span;i++){
            const int k=i%4;
            r.hz[k]=w.hz[at+i];r.hz[k+1]=w.hz[at+i+1];
            r.voiced[k]=w.voiced[at+i];
            if(write(user,r.render(m,s,k,out.corr[i],out.env[i]),HOP16))return false;
        }
    }
    return true;
}
#else
struct WideBuffer {
    Wide wide;
    Projector proj;
    static void* operator new(size_t,void* p)noexcept{return p;}
};
static_assert(sizeof(WideBuffer)<=60*1024 && alignof(WideBuffer)<=16,"C3 wide vocoder arena");
bool run_wide(const VocModel& m,VocState& s,const Frame* frames,int total,int n,
              int (*write)(void*,const H*,int),void* user){
    if(!frames || !write || s.time<0 || s.time>total || n<0 || n>total-s.time)return false;
    auto& buf=*new(ch8_voc_buf) WideBuffer;
    auto& w=buf.wide;
    auto& p=buf.proj;
    while(n>0){
        const int count=imin(n,WIDE_ROWS);
        p.encode(w,m,frames,s.time,total,count);
        auto& out=*new(&w.out) WideOut;
        bind_panel(fft,sizeof(fft));
        for(int at=0;at<count;at+=SPECTRAL_ROWS){
            const int span=imin(SPECTRAL_ROWS,count-at);
            const auto& rows=at?w.second:w.first;
            for(int i=0;i<span;i++){
                p.src[i]=rows.basis[i].view();
                p.dst[i]=i<4?env[i]:out.env[i-4];
            }
            p.project(m.basis,span);
            for(int i=0;i<span;i++){
                p.src[i]=rows.head[i].view();
                p.dst[i]=i<4?corr[i]:out.corr[i-4];
            }
            p.project(m.head,span);
            for(int i=0;i<span;i++){
                const int r=i%4;
                hz[r]=w.hz[at+i];hz[r+1]=w.hz[at+i+1];
                voiced[r]=w.voiced[at+i];
                const I* correction=i<4?corr[i]:out.corr[i-4];
                I* envelope=i<4?env[i]:out.env[i-4];
                if(write(user,render(m,s,r,correction,envelope),HOP16))return false;
            }
        }
        n-=count;
    }
    return true;
}
#endif
