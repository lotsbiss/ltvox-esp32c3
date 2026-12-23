// Optional IRAM and DRAM placement for the current ESP32-C3 firmware.
// These paths still access model data in flash. Do not call with cache off.
#ifdef CH8_C3_RENDER_IRAM
#define CH8_R_HOT(part) __attribute__((noinline,section(".iram1.ch8render_" #part)))
#else
#define CH8_R_HOT(part) __attribute__((noinline))
#endif
#if !defined(CH8_C3_MATH)
#error CH8_C3_RENDER requires CH8_C3_MATH for bit-exact exp knots
#endif
// Coarse knots in Q28, computed from the original integer polynomial.
// The residual is below 1/128 in magnitude. The guard below retains an
// exact fallback to the same reference if Q19 rounding may be affected.
static constexpr int render_gran=13;
static constexpr int render_base=(12.8_q+(1<<(render_gran-1)))>>render_gran;
static constexpr int render_end=(1.4_q+(1<<(render_gran-1)))>>render_gran;
struct RenderExp32 {
    I knot[render_base+render_end+1]={};
    constexpr RenderExp32(){
        for(int j=-render_base;j<=render_end;++j){
            I x=j*(1<<render_gran);
            I k=I(U(x+20*LN2+LN2/2)/U(LN2))-20;
            I r=I(U(x)*2048u-U(k)*744261118u);
            I z=exp_step32<8>(r,1<<30);
            knot[j+render_base]=k==2?z:I((U(z)+(1u<<(1-k)))>>(2-k));
        }
    }
};
#ifdef CH8_C3_RENDER_DRAM
static inline const I* render_sines(){return sine_lut;}
static inline const I* render_knots(){
    static constexpr RenderExp32 table __attribute__((section(".dram1.ch8render_knots"),aligned(4)))={};
    return table.knot;
}
struct RenderRoots32 {
    Cplx root[256]={};
    constexpr RenderRoots32(){
        for(int k=0;k<256;k++)root[k]=inverse_table.root[k];
    }
};
static inline const Cplx* render_roots(){
    static constexpr RenderRoots32 table __attribute__((section(".dram1.ch8render_roots"),aligned(4)))={};
    return table.root;
}
static inline const uint8_t* render_rev(){
    static constexpr Reverse7 table __attribute__((section(".dram1.ch8render_rev"),aligned(4)))={};
    return table.addr;
}
#else
static inline const I* render_sines(){return sine_lut;}
static inline const I* render_knots(){static constexpr RenderExp32 table={};return table.knot;}
static inline const Cplx* render_roots(){return inverse_table.root;}
static inline const uint8_t* render_rev(){return reverse7.addr;}
#endif

// Include inside VocScratch instead of render(). Other engines remain unchanged.
// A rounded shift by n bits only needs product bits [n-1,63]. On RV32
// multiply-high gives those bits directly after bounded operand scaling.
// floor((floor(x/2^(n-1))+1)/2) = floor((x+2^(n-1))/2^n), even for x<0.
static inline I high_round(I x,I y){
#if defined(__riscv) && __riscv_xlen == 32 && defined(__riscv_mul)
    // GCC may split signed 32x32->high into mulhu plus two sign products.
    I hi;
    __asm__("mulh %0, %1, %2" : "=r"(hi) : "r"(x), "r"(y));
    return (hi+1)>>1;
#else
    return (I((L(x)*y)>>32)+1)>>1;
#endif
}
static inline I high_round_u(I x,U y){
    return (I((L(x)*y)>>32)+1)>>1;
}
static __attribute__((noinline)) I spectral_slow32(I x){
    return expq(x);
}
static inline I spectral_exp32(I x){
    x=clip(x,-12.8_q,1.4_q);
    constexpr int half=1<<(render_gran-1);
    I j=(x+half)>>render_gran;
    I d=x-j*(2*half);
    I b=render_knots()[j+render_base];
    I residual=d*2048+((d*d+256)>>9);
    U v=U(b+high_round(residual*8,b))+256u;
    // Bound includes integer rounding of both reference evaluations,
    // knot and product rounding, and the quadratic Taylor remainder.
    U guard=2u+(U(b)>>23);
    // Test both tails [0,guard) and [512-guard,512) with one
    // rotation modulo 512. The positive Q28 knots give guard <= 257,
    // and the actual maximum (exp(1.4) in Q28) gives guard <= 131.
    if(__builtin_expect(((v+guard)&511u)<2*guard,0))
        return spectral_slow32(x);
    return I(v>>9);
}
// F0 is exp(clip(...,3.85,6.2)). Its Q32 increment lies in
// [2^23,2^27), as do all interpolated steps. For d < 8*step the
// estimate q=floor(d/floor(step/1024)) is at most 8192. Thus
// q*(step mod 1024) < 2^23 <= step, so at most one subtraction is
// needed. The exact remainder in (-step,step) fits a signed word
// even though both inputs to the subtraction can wrap. Repeat for
// the low 7 bits of the quotient. No 64-bit division in the pulse.
static inline U pulse_index32(U d,U step){
    U q=d/(step>>10);
    I r=I((d<<10)-q*step);
    if(r<0){--q;r+=I(step);}
    U f=U(r)/(step>>7);
    f-=I((U(r)<<7)-f*step)<0;
    return (q<<7)+f;
}
// For sparse excitation only visit nonzero samples in the FFT bound.
static inline U consume32(U room,I sample){
    U mag=sample<0?0u-U(sample):U(sample);
    return mag>room || room==0xffffffffu?0xffffffffu:room-mag;
}
// This U16 model has a nonnegative Q19 window in [0, ONE] and
// pulse knots in [-ONE, ONE]. For the fast inverse |value|<2^28.
// Splitting 14 extra bits between value and window permits signed MULSH.
static inline I win32(I value,I w){
    return high_round(value*8,w*2048);
}
static CH8_R_HOT(pulse) U excite32(const VocModel& m,VocState& s,I start,I end,I* wave,U room){
    I step=I(increment(start)),amp=amplitude(start);
    I ds=(I(increment(end))-step)/HOP16,da=(amplitude(end)-amp)/HOP16;
    U phase=s.phase;
    for(int j=0;j<HOP16;j++){
        step+=ds;amp+=da;phase+=U(step);
        I head=0,tail=0;
        if(phase+U(step)*8u-1u<U(step)*16u-1u){
            U d=phase>0x80000000u?0u-phase:phase;
            U b=pulse_index32(d,U(step));
            I i=I(b>>10),x=m.pulse[i],y=m.pulse[i+1];
            // |pulse| <= ONE, |amp| < 2^24 over the pitch domain.
            I pulse=x+(((y-x)*I(b&1023)+512)>>10);
            I out=high_round(pulse*1024,amp*16);
            head=win32(out,m.win[j]);
            tail=win32(out,m.win[j+200]);
            room=consume32(room,tail);
        }
        // The head uses the same immutable window on the next call.
        s.exc[j]=head;
        wave[j+200]=tail;
    }
    s.phase=phase;
    return room;
}
static inline Cplx phasor32(U phase,I h){
    // In one quadrant, compute sine and cosine from the same fraction.
    // Interpolation on a reversed interval produces exactly the same
    // tie result since one endpoint differs by an integer translation.
    U j=(phase>>20)&1023;
    I t=I(phase&0xfffff)*8;
    const I* left=render_sines()+j;
    const I* right=render_sines()+1023-j;
    I r=right[1],i=left[0];
    // Max LUT difference is < 2^21. h <= exp(1.4)*2^19 < 2^22.
    r+=high_round((right[0]-r)*1024,t);
    i+=high_round((left[1]-i)*1024,t);
    if(phase&0x40000000u){I tmp=r;r=-i;i=tmp;}
    if(phase&0x80000000u){r=-r;i=-i;}
    return {high_round(h*8,r),high_round(h*8,i)};
}
static __attribute__((noinline)) Cplx slow_mix32(Cplx f,Cplx q,I nr,I ni){
    Cplx a=product(f,q);
    return {add_mix(a.r,nr),add_mix(a.i,ni)};
}
// The immutable damping values are in [0, ONE]. The gain is at most
// exp(1.4) in Q19, and each noise sample has magnitude <=510*35473.
// Neither product needs saturation. Compute both in sequence to keep
// the two xorshift draws in exactly their original order.
static __attribute__((noinline)) void noise32(const VocModel& m,VocState& s,I v,I* noise,I* env){
    for(int j=0;j<257;++j){
        const I filter=ONE-high_round((ONE-m.damp[j])*8,v*2048);
        const I g=high_round(env[j]*8,filter*2048);
        const I a=s.random(),b=s.random();
        noise[j]=high_round(a*32,g*512);
        env[j]=high_round(b*32,g*512);
    }
}
static inline Cplx mix32(Cplx f,Cplx q,I nr,I ni){
    constexpr U a=1u<<25;
    if(__builtin_expect(((U(f.r)+a)|(U(f.i)+a))<2*a,1)){
        I p=f.r*32,w=f.i*32,u=q.r*512,v=q.i*512;
        I r=(I((L(p)*u-L(w)*v)>>32)+1)>>1;
        I i=(I((L(p)*v+L(w)*u)>>32)+1)>>1;
        return {r+nr,i+ni};
    }
    return slow_mix32(f,q,nr,ni);
}
template<int span>
static __attribute__((always_inline)) inline bool real_step32(Cplx* x){
    constexpr int half=span>>1;
    constexpr int step=256/span;
    for(int k=0;k<512;k+=span*2){
        I a=x[k].r,b=x[k+span].r;
        x[k].r=a+b;
        x[k+span]={a-b,0};
        x[k+half].i=-x[k+span+half].r;
#if LTVOX_SIMD
        if constexpr(span>=16){
            if(kernel_mode){
                if(!ltvox_s3_forward(x+k+1,x+k+span+1,x+k+span-1,render_roots()+step,step*8,half-1))
                    return false;
                continue;
            }
        }
#endif
        for(int j=1;j<half;++j){
            int t=j*step,i=j+k;
            I c=render_roots()[t].r,s=render_roots()[t].i;
            Cplx u=x[i],v=x[i+span];
            if constexpr(span<=8)if((v.r|v.i)==0){
                x[i+span-2*j]={u.r,-u.i};
                continue;
            }
            L y,w;
            if constexpr(span==4){
                y=L((v.r+v.i)*2)*(c*2);
                w=L((v.i-v.r)*2)*(c*2);
            }else{
                I p=v.r*4,q=v.i*4;
                y=L(p)*c+L(q)*s;w=L(q)*c-L(p)*s;
            }
            if(U(y)==0x80000000u)return false;
            I r=I(y>>32)+I(U(y)>>31),h=I(w>>32)+I(U(w)>>31);
            x[i]={u.r+r,u.i+h};
            x[i+span-2*j]={u.r-r,h-u.i};
        }
    }
    return true;
}
static CH8_R_HOT(fwd) void render_real32(Cplx* x,const I* real){
    // For any subtree the sum of absolute real inputs bounds its exact
    // unrounded output norm. Nine twiddles at <=1+2^-26, plus <=511
    // rounding units, increase even an INT32_MAX bound by less than 1024.
    // Leave room to multiply both real and imaginary operands by four.
    // The 2048-unit margin also covers accumulated Q30 roundoff.
    for(int j=0;j<128;++j){
        const I* p=real+render_rev()[j];
        I a=p[0],b=p[256],c=p[128],d=p[384];
        I e=a+b,f=a-b,g=c+d;
        x[4*j]={e+g,0}; x[4*j+1]={f,d-c}; x[4*j+2]={e-g,0};
    }
    if(!real_step32<4>(x) || !real_step32<8>(x) || !real_step32<16>(x) ||
       !real_step32<32>(x) || !real_step32<64>(x) || !real_step32<128>(x) ||
       !real_step32<256>(x))return real32_slow(x,real);
}


template<int span,bool first,bool quarter>
static __attribute__((always_inline)) inline void inverse_bin32(Cplx* x,I c,I s,int width){
    Cplx& v=x[width];
    I re,im;
    if constexpr(span==4){
        I p=(!quarter?v.r-v.i:-v.r-v.i)*4;
        I q=(!quarter?v.r+v.i:v.r-v.i)*4;
        re=I((L(p)*(s*2))>>32);
        im=I((L(q)*(s*2))>>32);
    }else{
        I p=v.r*8,q=v.i*8;
        re=I((L(p)*c-L(q)*s)>>32);
        im=I((L(p)*s+L(q)*c)>>32);
    }
    inverse_pair(x->r,v.r,re);
    if constexpr(!first)inverse_pair(x->i,v.i,im);
}
template<int span>
static __attribute__((always_inline)) inline void inverse_step32(Cplx* x,int width,int step){
    const int half=width>>1;
    for(int k=0;k<512;k+=width*2){
        Cplx& b=x[k+width];
        butterfly32<true>(x[k],b,b.r,b.i);
        Cplx& c=x[k+width+half];
        butterfly32<true>(x[k+half],c,-c.i,c.r);
    }
    // A quarter turn swaps sine and cosine. Reuse the same pair of
    // coefficients and omit the second quadrant of the DRAM table.
    for(int j=1;j<half;++j){
        Cplx root=render_roots()[j*step];
        inverse_bin32<span,true,false>(x+j,root.r,root.i,width);
        inverse_bin32<span,true,true>(x+j+half,-root.i,root.r,width);
    }
    for(int k=width*2;k<512;k+=width*2){
        for(int j=1;j<half;++j){
            Cplx root=render_roots()[j*step];
            inverse_bin32<span,false,false>(x+k+j,root.r,root.i,width);
            inverse_bin32<span,false,true>(x+k+j+half,-root.i,root.r,width);
        }
    }
}
static CH8_R_HOT(inv) void render_inverse32(Cplx* x,const I* bins,U bound){
    if(bound>=(1u<<28))return inverse32_slow(x,bins);
    const I *r=bins,*u=r+257;
    inverse32_head(x,{r[0],u[0]},{r[256],u[256]},{r[128],u[128]},{r[128],-u[128]});
    for(int j=1;j<128;++j){
        int s=render_rev()[j];
        inverse32_head(x+4*j,{r[s],u[s]},{r[256-s],-u[256-s]},
                              {r[128+s],u[128+s]},{r[128-s],-u[128-s]});
    }
    inverse_step32<4>(x,4,64);
#if LTVOX_SIMD
    if(kernel_mode){
        for(int width=8,step=32;width<512;width*=2,step>>=1){
            Cplx* v=x+width;
            const I a=x[0].r,b=v[0].r;
            x[0].r=(a+b+1)>>1;
            v[0].r=(a-b+1)>>1;
            const auto* root=render_roots()+step;
            ltvox_s3_inv_real(x+1,v+1,root,step*8,width-1);
            for(int k=width*2;k<512;k+=width*2){
                butterfly32<true>(x[k],v[k],v[k].r,v[k].i);
                ltvox_s3_inv_complex(x+k+1,v+k+1,root,step*8,width-1);
            }
        }
        return;
    }
#endif
    inverse_step32<8>(x,8,32);
    for(int width=16,step=16;width<256;width*=2,step>>=1)
        inverse_step32<0>(x,width,step);
    inverse_step32<256>(x,256,1);
}

CH8_R_HOT(mix) const H* render(const VocModel& m,VocState& s,int i,const I* c,I* e){
    // Keep the generic FFT helpers available to other users of the header.
    (void)&ch8::real32; (void)&ch8::inverse32;
#ifdef CH8_C3_FLOW
    auto& wave=(new(&bins) Bins)->data;
#endif
    U room=(1u<<29)-2048;
    if(!s.time)excite32(m,s,hz[i],hz[i],wave,room);
    for(int j=0;j<200;j++){
        I v=s.exc[j];
        wave[j]=v;
        if(v)room=consume32(room,v);
    }
    room=excite32(m,s,hz[i],hz[i+1],wave,room);
    for(int j=400;j<512;j++)wave[j]=0;
    if(room==(1u<<29)-2048)__builtin_memset(fft,0,257*sizeof(*fft));
    else if(room==0xffffffffu) real32_slow(fft,wave);
    else render_real32(fft,wave);
    const I v=voiced[i];
    // Decode the two interleaved bins together, including the same
    // end-point repeat as band(). Fold phase corrections into the
    // env row only after the network has finished using it.
    for(int k=0;k<127;k++){
        int j=2*k;
        I a=c[k],b=c[k+128],p=c[k+256];
        wave[j]=e[j]+a;
        wave[j+1]=e[j+1]+((a+c[k+1]+1)>>1);
        wave[j+257]=e[j]+b;
        wave[j+258]=e[j+1]+((b+c[k+129]+1)>>1);
        e[j+257]+=p;
        e[j+258]+=((p+c[k+257]+1)>>1);
    }
    for(int j=254;j<257;j++){
        wave[j]=e[j]+c[127];
        wave[j+257]=e[j]+c[255];
        e[j+257]+=c[383];
    }
    for(int j=0;j<514;j++)wave[j]=spectral_exp32(wave[j]);
    noise32(m,s,v,e,wave+257);
    U bound=0;
    for(int j=0;j<257;j++){
        I h=high_round(wave[j]*8,v*2048);
        Cplx out={e[j],wave[j+257]};
        if(__builtin_expect(h!=0,1)){
            const U angle=U((L(e[j+257])*683565276)>>19);
            out=mix32(fft[j],phasor32(angle,h),out.r,out.i);
        }
        I b=out.r,d=(j==0||j==256)?0:out.i;
        wave[j]=b;wave[j+257]=d;
        bound|=(U(b)+(1u<<27))|(U(d)+(1u<<27));
    }
    render_inverse32(fft,wave,bound);
#ifdef CH8_C3_FLOW
    auto& pcm=(new(&samples) Samples)->data;
#endif
    // The fast inverse proves |fft[j].r| < 1.415 * 2^27 + 1024.
    // Keep the full product when the spectrum required its slow path.
    if(__builtin_expect(bound<(1u<<28),1)){
        #pragma GCC unroll 2
        for(int j=0;j<200;j++){
            I y=s.tail[j]+win32(fft[j].r,m.win[j]);
            s.tail[j]=win32(fft[j+200].r,m.win[j+200]);
            pcm[j]=H(U(y)+ONE+8u>=2*ONE?(y<0?-32768:32767):((y+8)>>4));
        }
    }else{
        for(int j=0;j<200;j++){
            I y=s.tail[j]+mul(fft[j].r,m.win[j]);
            s.tail[j]=mul(fft[j+200].r,m.win[j+200]);
            pcm[j]=H(U(y)+ONE+8u>=2*ONE?(y<0?-32768:32767):((y+8)>>4));
        }
    }
    ++s.time;
    return pcm;
}

#undef CH8_R_HOT
