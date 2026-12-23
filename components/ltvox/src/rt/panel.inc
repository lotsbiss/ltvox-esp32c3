// An acoustic tile can reuse the panel scratch, except during vocoder
// projection where that area also holds live renderer tables and lookahead.
static B* panel_data;
static unsigned panel_capacity;
static void bind_panel(void* memory, unsigned capacity) {
    panel_data=static_cast<B*>(memory);
    panel_capacity=capacity;
}
static int kernel_mode = LTVOX_SIMD;
#if LTVOX_SIMD
extern "C" void ltvox_s3_copy(B*,const B*,int);
extern "C" void ltvox_s3_dot(I*,const B*,const B*,int,int);
alignas(16) static B voc_weights[128*PANEL];

// The model is stored as [way][input/4][output][4]. Each S3 tile
// uses [way][output][input] with a zero-extended final vector.
static void transpose_panel(B* dst,const B* w,int k,int n,int ways){
    const int stride=(k+15)&~15;
    for(int a=0;a<ways;++a){
        auto* out=reinterpret_cast<U*>(dst+a*n*stride);
        const auto* in=reinterpret_cast<const U*>(w+a*n*k);
        for(int i=0;i<k/4;++i){
            U* col=out+i;
            for(int j=0;j<n;++j)col[j*(stride/4)]=*in++;
        }
        if(k<stride)for(int j=0;j<n;++j)
            for(int i=k/4;i<stride/4;++i)out[j*(stride/4)+i]=0;
    }
}

// Pretranspose immutable, shared projection weights once on R8. Changing
// voices changes the offsets and scales used after a dot, never the tile.
// A failed optional allocation falls back to per-panel transposition.
struct PackedTile {const B* src; const B* dst; U shape;};
static const PackedTile* packed_index;
static bool packed_enabled;
static inline U tile_shape(int k,int n,int ways){return U(k)|(U(n)<<8)|(U(ways)<<16);}
static inline U tile_slot(const B* w){return (U(uintptr_t(w)>>2)*2654435761u)>>24;}
static const B* find_tile(const B* w,U shape){
    if(!packed_enabled)return nullptr;
    U h=tile_slot(w);
    for(;packed_index[h].src;h=(h+1)&255){
        if(packed_index[h].src==w && packed_index[h].shape==shape)return packed_index[h].dst;
    }
    return nullptr;
}
static __attribute__((noinline)) const B* s3_pack(const B* w,int k,int n,int ways,bool voc){
    if(!kernel_mode)return nullptr;
    const int stride=(k+15)&~15;
    B* dst=voc?voc_weights:panel_data;
    const unsigned capacity=voc?sizeof(voc_weights):panel_capacity;
    if(k<=0 || k>160 || (k&3) || (uintptr_t(w)&3) || (uintptr_t(dst)&15) ||
       U(ways*n*stride)>capacity)return nullptr;
    const B* cached=find_tile(w,tile_shape(k,n,ways));
    if(cached && !((ways*n*stride)&31))ltvox_s3_copy(dst,cached,ways*n*stride/32);
    else if(cached)__builtin_memcpy(dst,cached,ways*n*stride);
    else transpose_panel(dst,w,k,n,ways);
    return dst;
}
#else
static const B* s3_pack(const B*,int,int,int,bool){return nullptr;}
#endif
static inline void preload_panel(const B* src,int k,int n,int ways){
#if LTVOX_SIMD
    if(kernel_mode && packed_enabled){
        const B* p=find_tile(src,tile_shape(k,n,ways));
        if(p){ch8_preload(p,ways*((k+15)&~15)*n);return;}
    }
#endif
    ch8_preload(src,k*n*ways);
}
static __attribute__((noinline)) void s3_rows(I* out,const View* v,const B* w,
                           const B* packed,int k,int n,int count){
#if LTVOX_SIMD
    if(packed){
        alignas(16) B x[160];
        const int stride=(k+15)&~15;
        if(k<stride)__builtin_memset(x+k,0,stride-k);
        for(int i=0;i<count;++i){
            const B* row=v[i].x;
            if(k<stride || (uintptr_t(row)&15)){
                __builtin_memcpy(x,row,k);
                row=x;
            }
            ltvox_s3_dot(out+i*PANEL,row,packed,stride/16,n);
        }
        return;
    }
#endif
    int i=0;
    for(;i+1<count;i+=2)dotpair24(out+i*PANEL,out+(i+1)*PANEL,v[i].x,v[i+1].x,w,k,n);
    if(i<count)dotpanel(out+i*PANEL,v[i].x,w,k,n);
}

// Small front-end projections run once per phone. Read their immutable
// prepacked panels directly, without borrowing live decoder scratch.
static inline bool packed_front(I* out,const View* rows,const B* w,int k,int n,int count){
#if LTVOX_SIMD
    if(kernel_mode){
        const B* p=find_tile(w,tile_shape(k,n,1));
        if(p){
            s3_rows(out,rows,w,p,k,n,count);
            return true;
        }
    }
#endif
    return false;
}

// Single-way projection with two *separate* rounded products. At most
// 160 signed byte products give |dot| <= 2,621,440. For a row scale
// below 65536 the first multiply-high computes floor(dot*scale/128)
// and the rounded Q8 intermediate fits with one extra bit. The 36-tap
// basis has room for three extra bits, supporting 20-bit weight scales.
template<int Extra>
static inline void finish_single(I* __restrict out,int n,const I* bias,const I* weight,
                                 const I* dot,U scale) {
    const U factor=scale<<16;
    #pragma GCC unroll 2
    for(int j=0;j<n;++j) {
        I half,high;
        half=high_su(U(dot[j])<<9,factor);
        const I t=(half+1)>>1;
        high=high_su(U(t)<<Extra,U(weight[j])<<(15-Extra));
        out[j]=bias[j]+((high+1)>>1);
    }
}

// Finish Q8 and Q26 in two exact steps. An even input lets MULSH
// implement unsigned Q16 without a sign fixup branch. An S3 row has
// |dot| <= k*128^2, so (dot*scale+128)>>8 fits after the indicated
// extra shift if k*maxrow*(1<<extra) < 2^25 (allow one rounding unit).
#if LTVOX_SIMD
extern "C" void ltvox_s3_linear(I*,const B*,const B*,int,int,const void*);
#endif
struct S3Finish {
    I sw[PANEL],b0[PANEL];
    int extra;
    I row_gain;
    static bool fused(int k,U maxrow){
        return maxrow<32768 &&
               (k==36 || k==64 || k==96 || k==120 || k==128 || k==144);
    }
    __attribute__((noinline)) void linear(I* dst,const View& v,const B* weights,int k,int n){
#if LTVOX_SIMD
        alignas(16) B x[144];
        const int stride=(k+15)&~15;
        const B* row=v.x;
        if(k!=stride || (uintptr_t(row)&15)){
            if(k!=stride)__builtin_memset(x+k,0,stride-k);
            __builtin_memcpy(x,row,k);
            row=x;
        }
        row_gain=I(U(v.scale)<<16);
        ltvox_s3_linear(dst,row,weights,stride/16,n,this);
#endif
    }
    bool prepare(const Affine& map,int j,int n,int k,U maxrow,U maxw){
        if(!kernel_mode || k>160 || maxrow>=65536 || maxw>=(1u<<20))return false;
        extra=maxw<(1u<<18)?2:(maxw<(1u<<19)?3:4);
        if((U(k)*maxrow<<extra)>=(1u<<25)-1)return false;
        U range=0;
        for(int t=0;t<n;++t){
            U b=U(map.bias[j+t]);
            range|=b+(1u<<28);
            b0[t]=I(b+b+1);
            sw[t]=I(U(map.scale[j+t])<<(15-extra));
        }
        return range<(1u<<29);
    }
    template<int shift>
    __attribute__((always_inline)) inline void calc(I* __restrict dst,const I* dot,int n,I sx)const{
        const I gain=I((U(sx)<<16)^0x80000000u);
        #pragma GCC unroll 1
        for(int t=0;t<n;++t){
            const I d=dot[t];
            I h=high_ss(I(U(d)<<9),gain)+(d*256);
            I x=I(U((h+1)>>1)<<shift);
            dst[t]=(b0[t]+high_ss(x,sw[t]))>>1;
        }
    }
    __attribute__((noinline)) void apply(I* dst,const I* dot,int n,I sx)const{
        if(extra==2)calc<2>(dst,dot,n,sx);
        else if(extra==3)calc<3>(dst,dot,n,sx);
        else calc<4>(dst,dot,n,sx);
    }
};
static_assert(offsetof(S3Finish,extra)==256 && offsetof(S3Finish,row_gain)==260);
