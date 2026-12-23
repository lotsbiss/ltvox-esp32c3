// Keep every row at the same vector alignment without changing the
// external 168-byte token layout or the caller's arena alignment.
template<int N> struct TileRow : Row<N>{
    using Row<N>::operator=;
    I pad;
};
static_assert(sizeof(TileRow<144>)==160 && sizeof(TileRow<160>)==176);
struct DepthTap {H w[4]; I scale;};
#if LTVOX_SIMD
static_assert(sizeof(DepthTap)==12 && offsetof(Row<144>,scale)==144);
extern "C" I ltvox_s3_norm(const B*,const I*,const I*,I*,const I*);
extern "C" W ltvox_s3_stats(const B*,const B*);
extern "C" I ltvox_s3_depth(const Row<144>*,const Row<144>*,const Row<144>*,const DepthTap*,I*);
#endif
#if defined(CH8_C3_NORM) && defined(CH8_C3_STAGED)
struct WidePost {
    // Decoder normalization runs before any projection writes y[]. Reuse
    // two rows there for the gamma multipliers and an unpacked vector.
    static inline bool prepare(const Norm& m,I* gains){
        if(m.n!=144 || U(m.scale)>=(1u<<19))return false;
        for(int j=0;j<144;++j)
            gains[j]=I(U(m.scale*m.gamma[j])<<5);
        return true;
    }
    static __attribute__((noinline)) void norm(const I* __restrict beta,const I* __restrict gains,
            const Row<144>& input,Row<144>& out,I* __restrict data) {
        const I xs=input.scale;
        I sumq=0,sq=0;
#if LTVOX_SIMD
        if(kernel_mode && !(uintptr_t(input.x)&15)){
            alignas(16) static const B ones[16]={1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1};
            W stats=ltvox_s3_stats(input.x,ones);
            sumq=I(stats);sq=I(stats>>32);
        }else
#endif
        {
            #pragma GCC unroll 8
            for(int j=0;j<144;++j){
                I q=input.x[j];sumq+=q;sq+=q*q;
            }
        }
        const L sum=L(sumq)*xs;
        const I mean=divround(sum,144);
        const L var=L(sq)*xs*xs+(L(mean)*144-2*sum)*mean;
        const I stdev=I(isqrt(W(var/144)+2748779));
        const L inv=((L(1)<<(Q+25))+stdev/2)/stdev;

        // h = (q*A+B)>>25, with signed 8-bit q in [-127,127]. Split at
        // the radix point and center the remainders so q*al+bl fits in
        // int32_t, even for inv larger than 32 bits. The high sum is
        // evaluated modulo 2^32. Its final value h fits in signed Q19.
        const L A=L(xs)*inv,Bias=-L(mean)*inv+(1<<24);
        const U ah=U((A+(1<<24))>>25),bh=U((Bias+(1<<24))>>25);
        const I al=I(U(A)-(ah<<25)),bl=I(U(Bias)-(bh<<25));
#if LTVOX_SIMD
        if(kernel_mode){
            const I parts[4]={I(ah),I(bh),al,bl};
            I peak=ltvox_s3_norm(input.x,gains,beta,data,parts);
            out.z=0;
            quant(data,144,out.x,out.scale,out.sum,peak);
            return;
        }
#endif
        I hi=0,lo=0;
        #pragma GCC unroll 2
        for(int j=0;j<144;++j){
            I q=input.x[j];
            I h=I(U(q)*ah+bh+U((q*al+bl)>>25));
            // Store gamma without the unit offset. 4*h fits int32 and
            // the signed high product retains exactly one rounding bit.
            const I t=high_ss(h*4,gains[j]);
            I v=beta[j]+h+((t+1)>>1);
            data[j]=v;
            hi=imax(hi,v);lo=imin(lo,v);
        }
        out.z=0;
        quant(data,144,out.x,out.scale,out.sum,imax(hi,-lo));
    }

    static __attribute__((noinline)) void quant(const I* src,int n,B* dst,I& scale,I& sum,I peak){
        // A positive reciprocal is monotone. Negative ties round toward zero,
        // so q34hi(peak) also bounds abs(q34hi(-peak)).
        if(peak<572 || peak>0x7fffffff-63){
            I z;
            pack32(src,n,dst,scale,z,sum,false);
            return;
        }
        scale=(peak+63)/127;
        U inv=reciprocal34(U(scale));
        sum=q34hi(peak,inv)<=127?narrow32<false,false>(dst,src,n,inv,0)
                                :narrow32<false,true>(dst,src,n,inv,0);
    }
    static __attribute__((noinline)) void hidden(Row<160>& row,I* data,int n){
#if LTVOX_SIMD
        if(kernel_mode){
            I peak=ltvox_s3_silu(data,n,S3Gates::center(),S3Gates::Edge);
            row.z=0;
            quant(data,n,row.x,row.scale,row.sum,peak);
            return;
        }
#endif
        I hi=0,lo=0;
        #pragma GCC unroll 1
        for(int j=0;j<n;++j){
            I v=S3Gates::activate(data[j]);
            hi=imax(hi,v);lo=imin(lo,v);
            data[j]=v;
        }
        row.z=0;
        quant(data,n,row.x,row.scale,row.sum,imax(hi,-lo));
    }
    static __attribute__((noinline)) void add(Row<144>& row,I* __restrict data,int n,View skip){
        I hi=0,lo=0;
        const I offset=skip.z*skip.scale;
        #pragma GCC unroll 4
        for(int j=0;j<n;++j){
            I v=data[j]+skip.x[j]*skip.scale-offset;
            hi=imax(hi,v);lo=imin(lo,v);
            data[j]=v;
        }
        row.z=0;
        quant(data,n,row.x,row.scale,row.sum,imax(hi,-lo));
    }
};
#endif

// Reorder computation across time only. A panel is shared across many
// unchanged four-row kernels. All products, sums and rounding are identical.
// The C3 firmware supplies this scratch, aligned to 16 and free during the
// acoustic pass. Access to the model is serialized by the calling firmware.
#ifndef CH8_WIDE_FRAMES
#define CH8_WIDE_FRAMES 32
#endif


struct Wide {
    static constexpr int W=CH8_WIDE_FRAMES;
    static_assert(W>=12 && W%4==0,"four-row tiles and at least one convolution window");
    struct NormRows {
        TileRow<144> rows[W+8];
        static void* operator new(size_t,void* p)noexcept{return p;}
    };
    struct HiddenRows {
        TileRow<160> rows[W];
        static void* operator new(size_t,void* p)noexcept{return p;}
    };
    union { NormRows normalized; HiddenRows projected; };
    TileRow<144>* start_norm(){return (new(&normalized) NormRows)->rows;}
    TileRow<160>* start_hidden(){return (new(&projected) HiddenRows)->rows;}
    // S3 reads INT8 input rows directly. Only the output tiles need storage.
    struct Projection {
        I y[W*144];
        static void* operator new(size_t,void* p)noexcept{return p;}
    };
    struct Sums {
        I tmp[3][8*PANEL];
        static void* operator new(size_t,void* p)noexcept{return p;}
    };
    static constexpr int DW_ROWS=W/DW_R;
    static_assert(W==40 && DW_ROWS%4==0);
    struct SepUp {
        I y[W*64];
        TileRow<DW_CH> packed[DW_ROWS];
        I tmp[DW_CH];
        DepthTap taps[DW_CH];
        static void* operator new(size_t,void* p)noexcept{return p;}
    };
    static_assert(sizeof(SepUp)<=sizeof(Projection));
    struct Decoder {
        // Skip rows survive both decoder projections. The encoder needs
        // no skips, and can borrow this space for its wider output.
        union { SepUp up; Projection down; };
        TileRow<144> slots[W+4];
        Sums sums;
        static void* operator new(size_t,void* p)noexcept{return p;}
    };
    struct Slice {
        I y[32*144];
        Sums sums;
        static void* operator new(size_t,void* p)noexcept{return p;}
    };
    static_assert(sizeof(Slice)<=sizeof(Projection));
    union { Projection encode; Decoder dec; Slice slice; };
    View inputs[3][W];
    I* row(int i){return dec.down.y+144*i;}
    void start_decoder(){
        new(&dec) Decoder;
        new(&dec.down) Projection;
    }

    static void* operator new(size_t,void* p)noexcept{return p;}
    static Wide& acquire(){return *new(ch8_wide_buf) Wide;}
    static Wide& active(){return *reinterpret_cast<Wide*>(ch8_wide_buf);}

    // Split each input scale at Q8 before weighting the three taps.
    // By k<=160 and 0<=scale<65536 both byte sums are bounded by
    // 3*160*128*128*255+128 < 2^31. Their recombination, including
    // rounding, is bounded by 3*160*128*128*65535/256+1 < 2^31.
    static inline void finish3(I* __restrict out,int n,const I* bias,const I* scale,
                              const I* a,const I* b,const I* c,I x,I y,I z,bool small){
        if(small){
            const I xl=x&255,yl=y&255,zl=z&255;
            const I xh=x>>8,yh=y>>8,zh=z>>8;
            #pragma GCC unroll 2
            for(int j=0;j<n;++j){
                const I u=a[j],v=b[j],w=c[j];
                const I lo=u*xl+v*yl+w*zl;
                const I hi=u*xh+v*yh+w*zh;
                const I t=hi+((lo+128)>>8);
                I r;
                r=high_su(t,U(scale[j])<<15);
                out[j]=bias[j]+((r+1)>>1);
            }
        }else batch_finish24<3>(out,n,bias,scale,a,b,c,x,y,z);
    }

    // 'count' valid rows followed, if needed, by copies of the last row
    // confined to the last four-row kernel. Never commit a padded result.
    template<int Ways,bool Separated=false> __attribute__((noinline))
    void affine(const Affine& m,int count,I* y,Sums& sums){
        const int stride=(Ways==3||Separated)?m.o:144;
        const int k=m.n/Ways,tiles=(count+3)/4;
        preload_panel(m.w,k,imin(PANEL,m.o),Ways);
        U maxrow=0;
        for(int a=0;a<Ways;++a)
            for(int i=0;i<count;++i)maxrow|=U(inputs[a][i].scale);
        for(int j=0;j<m.o;j+=PANEL){
            const int n=imin(PANEL,m.o-j);
            U maxw=0;
            #pragma GCC unroll 4
            for(int i=0;i<n;++i)maxw|=U(m.scale[j+i]);
            const bool small=k<=160 && maxrow<65536u && maxw<(Ways==3?131072u:262144u);
            S3Finish post;
            const bool fast=Ways==1 && post.prepare(m,j,n,k,maxrow,maxw);
            const B* w=m.w+j*m.n;
#ifdef CH8_C3_PANEL_CACHE
            const B* packed=s3_pack(w,k,n,Ways,false);
            if(j+n<m.o)preload_panel(m.w+(j+n)*m.n,k,imin(PANEL,m.o-j-n),Ways);
#endif
            if(fast && packed && S3Finish::fused(k,maxrow)){
                for(int i=0;i<count;++i)
                    post.linear(y+i*stride+j,inputs[0][i],packed,k,n);
                continue;
            }
            for(int q=0;q<tiles;q+=2){
                auto& tmp=sums.tmp;
                const int rem=count-4*q;
                for(int a=0;a<Ways;++a){
                    const B* pa=packed?packed+a*n*((k+15)&~15):nullptr;
                    s3_rows(tmp[a],inputs[a]+4*q,w+a*k*n,pa,k,n,imin(rem,8));
                }
                for(int u=0;u<8 && u<rem;++u){
                    const int i=q*4+u,z=u*PANEL;
                    if constexpr(Ways==3)
                        finish3(y+i*stride+j,n,m.bias+j,m.scale+j,tmp[0]+z,tmp[1]+z,tmp[2]+z,
                            inputs[0][i].scale,inputs[1][i].scale,inputs[2][i].scale,small);
                    else if constexpr(Ways==2){
                        // Both rank slices have identical input scale. Round
                        // just once, after summing the two exact INT32 dots.
                        const I xs=inputs[0][i].scale;
                        for(int l=0;l<n;++l){
                            I dot=tmp[0][z+l]+tmp[1][z+l];
                            y[i*stride+j+l]=m.bias[j+l]+rescale(L(dot)*xs,m.scale[j+l]);
                        }
                    }else if(fast)
                        post.apply(y+i*stride+j,tmp[0]+z,n,inputs[0][i].scale);
                    else if(small)
                        finish_single<1>(y+i*stride+j,n,m.bias+j,m.scale+j,tmp[0]+z,inputs[0][i].scale);
                    else
                        batch_finish24<1>(y+i*stride+j,n,m.bias+j,m.scale+j,tmp[0]+z,nullptr,nullptr,
                            inputs[0][i].scale,0,0);
                }
            }
        }
    }
    void lower(const Affine& m,int count){
        affine<1>(m,count,dec.down.y,dec.sums);
    }
    // Preserve the decoder history after the projection scratch.
    void partial_residual(const Residual& m,int count){
        const int g=m.gap;
        if(count>32 || m.up.n!=384 || m.down.o!=128)__builtin_trap();
        for(int a=0;a<3;++a)
            for(int i=0;i<count;++i)inputs[a][i]=normalized.rows[i+a*g].view();
        auto* p=new(&slice) Slice;
        affine<3>(m.up,count,p->y,p->sums);
        auto* hidden=start_hidden();
        for(int i=0;i<count;++i){
            WidePost::hidden(hidden[i],p->y+144*i,144);
            inputs[0][i]=hidden[i].view();
        }
        start_decoder();
        lower(m.down,count);
    }
    // Depth filters are [time][rank][channel]. All ranks share one
    // activation scale per row. Split only at the 144-input dot kernel.
    static __attribute__((noinline)) void depth_row(const Row<144>& a,const Row<144>& b,
              const Row<144>& c,const B* w,const I* scale,I* __restrict t,Row<DW_CH>& packed,const DepthTap* taps) {
        const I sa=a.scale,sb=b.scale,sc=c.scale;
        I hi=0,lo=0;
        // Signed inputs and weights have magnitude <=127. Export checks
        // Q26 weight scales fit 24 bits, allowing one mulh and rounding.
        if(sa+sb+sc<=132000){
#if LTVOX_SIMD
            if(kernel_mode && taps){
                const I peak=ltvox_s3_depth(&a,&b,&c,taps,t);
                packed.z=0;
                WidePost::quant(t,DW_CH,packed.x,packed.scale,packed.sum,peak);
                return;
            }
#endif
            for(int h=0;h<DW_R;++h){
                const int off=h*144;
                const B* p=w+off;
                #pragma GCC unroll 1
                for(int j=0;j<144;++j){
                    I v=(sa*a.x[j])*p[j]+(sb*b.x[j])*p[DW_CH+j]+(sc*c.x[j])*p[2*DW_CH+j];
                    I prod;
                    prod=high_ss(v,I(U(scale[off+j])<<7));
                    I z=(prod+1)>>1;
                    t[off+j]=z;hi=imax(hi,z);lo=imin(lo,z);
                }
            }
        }else{
            for(int k=0;k<DW_CH;++k){
                const int j=k%144;
                L v=L(sa)*a.x[j]*w[k]+L(sb)*b.x[j]*w[DW_CH+k]+L(sc)*c.x[j]*w[2*DW_CH+k];
                I z=rsh(v*scale[k],26);
                t[k]=z;hi=imax(hi,z);lo=imin(lo,z);
            }
        }
        packed.z=0;
        WidePost::quant(t,DW_CH,packed.x,packed.scale,packed.sum,imax(hi,-lo));
    }
    void separated(const Residual& m,int count,int offset,SepUp& scratch){
        const int g=m.gap;
        const B* w=m.up.w-7*DW_CH;
        const I* scale=reinterpret_cast<const I*>(w+3*DW_CH);
        static_assert(DW_R==1);
        const DepthTap* taps=nullptr;
        if(kernel_mode){
            taps=scratch.taps;
            for(int j=0;j<DW_CH;++j)
                scratch.taps[j]={{w[j],w[j+144],w[j+288],0},I(U(scale[j])<<7)};
        }
        for(int start=0;start<count;start+=DW_ROWS){
            const int n=imin(DW_ROWS,count-start);
            for(int u=0;u<n;++u){
                const auto* x=normalized.rows+offset+start+u;
                auto& packed=scratch.packed[u];
                depth_row(x[0],x[g],x[2*g],w,scale,scratch.tmp,packed,taps);
                for(int h=0;h<DW_R;++h)
                    inputs[h][u]={packed.x+h*144,packed.scale,0,0};
            }
            affine<DW_R,true>(m.up,n,scratch.y+start*64,dec.sums);
        }
    }

    void residual(const Residual& m,int count,int offset,Sums* encoder=nullptr){
        const int g=m.gap;
        auto* norm=normalized.rows;
        if(encoder)for(int i=0;i<count;++i){
            inputs[0][i]=norm[offset+i].view();
            inputs[1][i]=norm[offset+i+g].view();
            inputs[2][i]=norm[offset+i+2*g].view();
        }
        // The model loader fixes these dimensions. Guard this overlay
        // against accidental reuse for a wider model or a new gap.
        if(g<1 || (encoder ? (m.up.o!=144 || g>3)
                           : (m.up.o!=64 || g>4 || g==3)) || m.down.o>144)
            __builtin_trap();
        I* y;
        if(encoder){
            auto* p=new(&encode) Projection;
            y=p->y;
            affine<3>(m.up,count,y,*encoder);
        }else{
            auto* p=new(&dec.up) SepUp;
            y=p->y;
            separated(m,count,offset,*p);
        }
        // The upper projection has consumed all normalized input rows.
        auto* hidden=start_hidden();
        for(int i=0;i<count;++i){
#if defined(CH8_C3_NORM) && defined(CH8_C3_STAGED)
            WidePost::hidden(hidden[i],y+i*m.up.o,m.up.o);
#else
            batch_silu24(y+i*m.up.o,m.up.o);
            hidden[i].pack(y+i*m.up.o,m.up.o);
#endif
            inputs[0][i]=hidden[i].view();
        }
        // Hidden rows are packed. Down now owns the same storage.
        if(encoder)new(&dec) Decoder;
        new(&dec.down) Projection;
        lower(m.down,count);
    }
};
#ifndef CH8_WIDE_BYTES
#define CH8_WIDE_BYTES 83968
#endif
static_assert(sizeof(Wide)<=CH8_WIDE_BYTES,"adjust allocated ch8_wide_buf for this batch size");
