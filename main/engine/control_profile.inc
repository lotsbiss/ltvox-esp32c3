// One producer, like the decoder ring. All factors multiply the original
// per-speaker Q19 calibration, never a value from the previous selection.
struct ControlProfile {
    // These controls shape the existing stress/gain envelopes. Keep lexical
    // tone and the original question features, including during live fades.
    struct Contour {
        I onset,stress,final,level,punch,taper,knee;
    };
    static constexpr I speed_scale(unsigned step){
        return step<=15 ? ratio(45+2*step,75) : ratio(15+imin(step,30),30);
    }
    static constexpr I pause_scale(unsigned step){
        constexpr I p[]={0.10_q,0.20_q,0.34_q,0.52_q,0.74_q,ONE,
                         1.30_q,1.65_q,2.05_q,2.50_q,3.00_q};
        return p[imin(step,10)];
    }
    struct Parameters { Profile p; English e; Contour arc; };
    // Anchors 0..3 come from the original model. A style owns no new
    // network weights. Factors are applied to a fresh calibration each time.
    static void preset(Profile& p,English& e,Contour& a,int mode,I& tempo){
        a={};
        switch(mode){
        case 2: // News. Even pacing, distinct articulation and clause starts.
            tempo=mul(tempo,1.10_q);
            p.pause=mul(p.pause,1.22_q);
            p.pitch=mul(p.pitch,1.042_q);
            p.clarity=mul(p.clarity,1.035_q);
            p.express=0.835_q; p.swing=0.40_q; p.cadence=0.54_q;
            p.joy=0.31_q; p.bright=1.28_q;
            e.detail=mul(e.detail,1.028_q);
            e.consonants=mul(e.consonants,1.42_q);
            e.swing=mul(e.swing,0.48_q);
            a={0.68_q,0.39_q,-0.94_q,-0.010_q,0.065_q,-0.025_q,0};
            break;
        case 4: // Gentle. Longer syllables and progressively softer release.
            tempo=mul(tempo,0.88_q);
            p.pause=mul(p.pause,1.25_q);
            p.pitch=mul(p.pitch,0.977_q);
            p.clarity=mul(p.clarity,0.95_q);
            p.express=0.885_q; p.swing=1.10_q; p.cadence=0.30_q;
            p.joy=0.28_q; p.bright=0.27_q; p.soft=0.35_q;
            e.detail=mul(e.detail,0.96_q);
            e.consonants=mul(e.consonants,0.46_q);
            e.soft=mul(e.soft,0.42_q);
            e.swing=mul(e.swing,0.73_q);
            a={-0.26_q,0.42_q,0.16_q,-0.232_q,-0.023_q,-0.160_q,0};
            break;
        case 5: // Serious. Low register with a measured declarative fall.
            tempo=mul(tempo,0.99_q);
            p.pause=mul(p.pause,1.38_q);
            p.pitch=mul(p.pitch,0.877_q);
            p.express=0.775_q; p.cadence=0.31_q; p.swing=0.69_q;
            p.joy=0.075_q; p.bright=0.77_q;
            e.swing=mul(e.swing,0.53_q);
            e.curve=mul(e.curve,0.77_q);
            a={0.25_q,0.08_q,-1.25_q,-0.060_q,0.058_q,-0.120_q,0};
            break;
        case 6: // Urgent. Stronger initial stress and a short release.
            // Preserve the top end of the speed slider without asking the
            // final fast + urgent combination to run at 1.755x.
            tempo=tempo<=ONE ? mul(tempo,1.17_q) : 1.17_q+mul(tempo-ONE,0.76_q);
            p.pause=mul(p.pause,0.68_q);
            p.pitch=mul(p.pitch,1.052_q);
            p.express=1.075_q; p.cadence=1.29_q; p.swing=0.73_q;
            p.joy=1.18_q; p.bright=1.16_q;
            e.consonants=mul(e.consonants,1.28_q);
            e.swing=mul(e.swing,1.16_q);
            a={0.91_q,0.84_q,-0.64_q,-0.050_q,0.060_q,-0.036_q,0};
            break;
        }
    }
    // Compose these additions before the normal cross-frame smoothing.
    // The onset is nonzero for each of the four extra envelopes.
    __attribute__((noinline)) void accent(I onset,I focus,I end,I question,
                                          I& semi,I& gain)const{
        const auto& a=current.arc;
        const I release=mul(end,ONE-question);
        semi+=mul(a.onset,onset)+mul(a.stress,focus)+mul(a.final,release);
        gain+=a.level+mul(a.punch,imax(focus,onset))+mul(a.taper,end);
    }
    Parameters current,target;
    I pitch_goal,clarity_goal;
    uint32_t version;
    unsigned remaining;
    bool text,clock_pending;
    uint16_t applied_clock;
    static uint16_t clock_key(){
        const auto& u=lt_ctrl_current;
        return uint16_t(u.s | (unsigned(u.p)<<5) | (unsigned(u.w)<<9) | (unsigned(u.m)<<13));
    }
    static bool neutral(const lt_control_t& u){
        return u.s==15 && u.t==5 && u.e==5 && u.p==5 && u.c==5 &&
               u.w==5 && u.j==5 && u.b==5 && u.f==5;
    }
    static I factor(unsigned x){
        return ratio(5+imin(x,10),10);  // 0.5 .. 1.5
    }
    static __attribute__((noinline)) void scale(Parameters& dst,const AcousticModel& m,
                                                 int mode,const lt_control_t& u){
        dst.p=m.profile(lt_ctrl_base_style(mode));
        dst.e=m.en;
        auto& p=dst.p;
        I tempo=speed_scale(u.s);
        preset(p,dst.e,dst.arc,mode,tempo);
        // Raise the soft knee more slowly than the requested pitch.
        // The final vocoder safety limits still apply to every voice.
        static constexpr I pitch_factor[]={
            0.749153538_q,0.793700526_q,0.840896415_q,0.890898718_q,0.943874313_q,
            ONE,1.059463094_q,1.122462048_q,1.189207115_q,1.259921050_q,1.334839854_q
        };
        dst.arc.knee=imax(0,imin(u.t,10)-5)*divq(mul(LN2,0.70_q),12*0.32925287_q);
        p.speed=mul(p.speed,tempo);
        p.pitch=mul(p.pitch,pitch_factor[imin(u.t,10)]);
        p.express=mul(p.express,ratio(20+imin(u.e,10),25));
        p.pause=mul(p.pause,pause_scale(u.p));
        p.cadence=mul(p.cadence,factor(u.c));
        p.swing=mul(p.swing,factor(u.w));
        p.joy=mul(p.joy,factor(u.j));
        p.bright=mul(p.bright,factor(u.b));
        p.soft=mul(p.soft,factor(u.f));
        // English has its own stress curve, swing, consonant boost
        // and unstressed gain instead of the Mandarin tone controls.
        dst.e.curve=mul(dst.e.curve,factor(u.c));
        dst.e.swing=mul(dst.e.swing,factor(u.w));
        dst.e.consonants=mul(dst.e.consonants,factor(u.b));
        dst.e.soft=mul(dst.e.soft,factor(u.f));
    }
    void select(const AcousticModel& m,int style,const Profile*& cfg,const English*& en){
        version=lt_ctrl_version;
        remaining=0;
        clock_pending=false;
        applied_clock=clock_key();
        const auto& u=lt_ctrl_current;
        if(text)style=u.m;
        if(!text || ((style==0 || style==1 || style==3) && neutral(u))){
            current.arc={};
            cfg=&m.profile(style);
            en=&m.en;
        }else{
            scale(current,m,style,u);
            cfg=&current.p;
            en=&current.e;
        }
    }
    // Freeze the timebase until a safe boundary. A split encoder must
    // reuse its original clock even if a slider moves mid-pass.
    __attribute__((noinline)) void retarget(const AcousticModel& m,bool english,
                                           const Profile*& cfg,const English*& en){
        version=lt_ctrl_version;
        const auto& u=lt_ctrl_current;
        scale(target,m,u.m,u);
        if(cfg!=&current.p){current.p=*cfg;current.e=*en;}
        cfg=&current.p;
        en=&current.e;
        const auto& p=target.p;
        const auto& e=target.e;
        const I rate=english?mul(divq(p.pitch,1.026_q),e.pitch_center):p.pitch;
        pitch_goal=divq(lnq(rate),0.32925287_q);
        clarity_goal=english?mul(divq(p.clarity,1.12_q),e.detail):p.clarity;
        // Only unprojected complete words/syllables may change time.
        clock_pending=applied_clock!=clock_key();
        remaining=8;
    }
    __attribute__((noinline)) void advance(I& pitch,I& clarity){
        // Eight 12.5 ms steps. A new slider event restarts from the actual
        // intermediate state. The final step lands on the exact target.
        static constexpr I inv[]={0,ONE,ONE/2,ONE/3,ONE/4,ONE/5,ONE/6,ONE/7,ONE/8};
        const I k=inv[remaining--];
        auto lerp=[k](I& x,I y){x+=mul(y-x,k);};
        auto& p=current.p;
        auto& e=current.e;
        const auto& q=target.p;
        const auto& t=target.e;
        lerp(pitch,pitch_goal);
        lerp(clarity,clarity_goal);
        lerp(p.pitch,q.pitch);
        lerp(p.clarity,q.clarity);
        lerp(p.express,q.express);
        lerp(p.cadence,q.cadence);
        lerp(p.joy,q.joy);
        lerp(p.bright,q.bright);
        lerp(p.soft,q.soft);
        lerp(e.curve,t.curve);
        lerp(e.swing,t.swing);
        lerp(e.consonants,t.consonants);
        lerp(e.soft,t.soft);
        auto& arc=current.arc;
        const auto& src=target.arc;
        lerp(arc.onset,src.onset);
        lerp(arc.stress,src.stress);
        lerp(arc.final,src.final);
        lerp(arc.level,src.level);
        lerp(arc.punch,src.punch);
        lerp(arc.taper,src.taper);
        lerp(arc.knee,src.knee);
    }
};
static ControlProfile control_profile;
