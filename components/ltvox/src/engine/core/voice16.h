#pragma once
#include "q8base.h"
namespace ch8 {
#include "native_fft.inc"
#if LTVOX_SIMD
extern "C" int ltvox_s3_forward(Cplx*,Cplx*,Cplx*,const Cplx*,int,int);
extern "C" void ltvox_s3_inv_complex(Cplx*,Cplx*,const Cplx*,int,int);
extern "C" void ltvox_s3_inv_real(Cplx*,Cplx*,const Cplx*,int,int);
#endif

constexpr int FRAME_RING=8, HOP16=200;
struct FilterBlock {
    Norm norm;
    Affine up,down;
    void load(Reader& r){norm.load(r,96);up.load(r,96,128);down.load(r,128,96);}
};
struct VocModel {
    const I *mu,*inv,*damp,*win,*pulse;
    Affine stem,head,basis;
    FilterBlock block[2];
    Norm norm;
    I noise;
    bool load(const void* data,size_t bytes){
        Reader r(data,bytes,"N16V32V1");
        mu=r.ints(3);inv=r.ints(3);
        stem.load(r,120,96);
        for(auto& b:block)b.load(r);
        norm.load(r,96);
        head.load(r,96,384);basis.load(r,36,514);
        damp=r.ints(257);win=r.ints(400);pulse=r.ints(1025);noise=r.integer();
        return r.done();
    }
};
struct VocState {
    U phase,rng;
    int time;
    I exc[HOP16],tail[HOP16];
    void reset(){
        phase=0;rng=0x96ef4e35u;time=0;
        for(I& v:tail)v=0;
    }
    // Four independent approximately uniform bytes per normal variate.
    // The sum has std ~147.8, target spectral std is ten in Q19.
    I random(){
        U x=rng;
        x^=x<<13;x^=x>>17;x^=x<<5;rng=x;
        U t=(x&0x00ff00ffu)+((x>>8)&0x00ff00ffu);
        return (I((t+(t>>16))&65535)-510)*35473;
    }
};
struct alignas(8) VocScratch {
    static void* operator new(size_t,void* p)noexcept{return p;}
    // Maximum four output frames. One frame ahead and one back.
#ifdef CH8_VOC_WIDE
    I hz[5],voiced[4];
#ifndef CH8_C3_FLOW
    I corr[4][384],env[4][514];
#endif
#else
    I hz[5],voiced[4],in[6][40];
    I hidden[4][96],buf[4][128],corr[4][384],env[4][514];
    Row<128> row[4];
#endif
#if defined(CH8_C3_FLOW) && defined(CH8_C3_RENDER)
    // The inverse consumes all frequency bins before PCM conversion.
    struct Bins {
        I data[514];
        static void* operator new(size_t,void* p)noexcept{return p;}
    };
    struct Samples {
        H data[HOP16];
        static void* operator new(size_t,void* p)noexcept{return p;}
    };
    union {Bins bins; Samples samples;};
    Cplx fft[512];
#else
    I wave[514];
    Cplx fft[512];
    H pcm[200];
#endif
    static I pitch(const Frame& f){
        return expq(clip(mul(from10(f.v[0]),0.32925287_q)+4.95309067_q,3.85_q,6.2_q));
    }
    static void input(const VocModel& m,const Frame& f,I* x){
        x[0]=mul(from10(f.v[0])-m.mu[0],m.inv[0]);
        x[1]=2*sigmoid(from10(f.v[1]))-ONE;
        x[2]=mul(from10(f.v[2])-m.mu[1],m.inv[1]);
        for(int k=3;k<38;++k)x[k]=from10(f.v[k]);
        x[38]=mul(from10(f.v[38])-m.mu[2],m.inv[2]);x[39]=0;
    }
#ifndef CH8_VOC_WIDE
    template<size_t Dst> static void project(const Affine& map,I (&y)[4][Dst],const View* a,int n){
        if(n==1)map.apply(y[0],a[0]);
        else affine4<1>(map,y,a);
    }
    void network(const VocModel& m,const VocState& s,const Frame* ring,int total,int n){
        View a[4];
        for(int i=0;i<n+2;++i){
            const int t=s.time+i-1;
            if(t<0||t>=total){for(I& x:in[i])x=0;}
            else input(m,ring[t&(FRAME_RING-1)],in[i]);
            if(i>0)hz[i-1]=pitch(ring[imin(total-1,t)&(FRAME_RING-1)]);
        }
        for(int i=0;i<n;i++){
            voiced[i]=(in[i+1][1]+ONE)/2;
            row[i].pack(in[i+1]+2,36);
        }
        for(int i=0;i<(n==1?1:4);i++)a[i]=row[imin(i,n-1)].view();
        project(m.basis,env,a,n);
        for(int i=0;i<n;i++){
            for(int k=0;k<3;++k)for(int j=0;j<40;++j)buf[i][40*k+j]=clip(in[i+k][j],-5_q,5_q);
            row[i].pack(buf[i],120);
        }
        for(int i=0;i<(n==1?1:4);i++)a[i]=row[imin(i,n-1)].view();
        project(m.stem,hidden,a,n);
        for(const auto& b:m.block){
            for(int i=0;i<(n==1?1:4);i++){
                for(int j=0;j<96;++j)buf[i][j]=hidden[i][j];
                b.norm.apply(buf[i]);row[i].pack(buf[i],96);a[i]=row[i].view();
            }
            project(b.up,buf,a,n);
            for(int i=0;i<(n==1?1:4);i++){
                silu24(buf[i],128);row[i].pack(buf[i],128);a[i]=row[i].view();
            }
            project(b.down,buf,a,n);
            for(int i=0;i<(n==1?1:4);i++)for(int j=0;j<96;j++)hidden[i][j]+=buf[i][j];
        }
        for(int i=0;i<(n==1?1:4);i++){
            m.norm.apply(hidden[i]);row[i].pack(hidden[i],96);a[i]=row[i].view();
        }
        project(m.head,corr,a,n);
    }
#endif
    static U increment(I f){return U((L(f)*8192+8000)/16000);}
    static I amplitude(I f){return I(isqrt(W(ratio(L(16000)*ONE,f))*ONE));}
    void excite(const VocModel& m,VocState& s,I start,I end){
        I step=I(increment(start)),amp=amplitude(start);
        I ds=(I(increment(end))-step)/HOP16,da=(amplitude(end)-amp)/HOP16;
        U phase=s.phase;
        for(int j=0;j<HOP16;j++){
            step+=ds;amp+=da;phase+=U(step);
            U d=phase>0x80000000u?0u-phase:phase;
            I value=0;
            if(d<U(step)*8u){
                U b=U((W(d)<<17)/U(step));
                I i=I(b>>10),x=m.pulse[i],y=m.pulse[i+1];
                value=mul(x+rsh(L(y-x)*(b&1023),10),amp);
            }
            s.exc[j]=value;
        }
        s.phase=phase;
    }
    static I band(const I* a,int j){
        I v=a[imin(j>>1,127)];
        if(!(j&1)||j>=255)return v;
        return (v+a[(j>>1)+1]+1)>>1;
    }
#ifdef CH8_VOC_WIDE
    #include "voice_wide.inc"
#endif
#ifdef CH8_C3_RENDER
    #include "render32.inc"
#else
    const H* render(const VocModel& m,VocState& s,int i){
        if(!s.time)excite(m,s,hz[i],hz[i]);
        for(int j=0;j<200;j++)wave[j]=mul(s.exc[j],m.win[j]);
        excite(m,s,hz[i],hz[i+1]);
        for(int j=0;j<200;j++)wave[j+200]=mul(s.exc[j],m.win[j+200]);
        for(int j=400;j<512;j++)wave[j]=0;
        real32(fft,wave);
        const I* c=corr[i];const I* e=env[i];
        const I v=voiced[i];
        U bound=0;
        for(int j=0;j<257;j++){
            I h=mul(expq(clip(e[j]+band(c,j),-12.8_q,1.4_q)),v);
            I g=mul(expq(clip(e[j]+band(c+128,j),-12.8_q,1.4_q)),ONE-mul(v,ONE-m.damp[j]));
            g=mul(g,m.noise);
            I ph=e[257+j]+band(c+256,j);
            U angle=U((L(ph)*683565276)>>19);
            I re=rsh(L(h)*cos30(angle),30),im=rsh(L(h)*sin30(angle),30);
            Cplx a=product(fft[j],{re,im});
            I nr=s.random(),ni=s.random();
            I b=add_mix(a.r,mul_safe(nr,g)),d=add_mix(a.i,mul_safe(ni,g));
            if(j==0||j==256)d=0;
            wave[j]=b;wave[j+257]=d;
            bound|=(U(b)+(1u<<27))|(U(d)+(1u<<27));
        }
        inverse32(fft,wave,bound);
        for(int j=0;j<200;j++){
            I y=s.tail[j]+mul(fft[j].r,m.win[j]);
            s.tail[j]=mul(fft[j+200].r,m.win[j+200]);
            pcm[j]=H(clip(rsh(y,Q-15),-32768,32767));
        }
        ++s.time;
        return pcm;
    }
#endif
};
} // namespace ch8
