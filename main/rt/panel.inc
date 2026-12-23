// One private panel per in-flight projection. Inputs and the model are
// immutable. Keep the original address so a checked packed MAC can use
// the exact per-group bounds generated for that slice of the model.
static B* panel_data;
static unsigned panel_capacity;
static const B* panel_origin;
static U panel_size;
static void bind_panel(void* memory, unsigned capacity) {
    panel_data=static_cast<B*>(memory);
    panel_capacity=capacity;
    panel_size=0;
}

static __attribute__((noinline,section(".iram1.ch8_panel")))
const B* cache_panel(const B* source, int bytes) {
    if (U(bytes)>panel_capacity || (bytes&31) || (uintptr_t(source)&3)) return source;
    panel_origin=source;
    panel_size=U(bytes);
    const U* in=reinterpret_cast<const U*>(source);
    U* out=reinterpret_cast<U*>(panel_data);
    // Keep the same order of Flash reads. Copy four 32-byte lines
    // per loop when the panel is full, then consume any short tail.
    auto line=[](U* to,const U* from){
        U a=from[0], b=from[1], c=from[2], d=from[3];
        U e=from[4], f=from[5], g=from[6], h=from[7];
        to[0]=a; to[1]=b; to[2]=c; to[3]=d;
        to[4]=e; to[5]=f; to[6]=g; to[7]=h;
        __asm__ volatile("" ::: "memory");
    };
    const U* stop=in+(bytes&~127)/4;
    while(in!=stop){
        line(out,in); line(out+8,in+8);
        line(out+16,in+16); line(out+24,in+24);
        out+=32; in+=32;
    }
    stop+=(bytes&127)/4;
    for(;in!=stop;in+=8,out+=8)line(out,in);
    return panel_data;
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
        __asm__("mulhsu %0,%1,%2":"=r"(half):"r"(U(dot[j])<<9),"r"(factor));
        const I t=(half+1)>>1;
        __asm__("mulhsu %0,%1,%2":"=r"(high):"r"(U(t)<<Extra),"r"(U(weight[j])<<(15-Extra)));
        out[j]=bias[j]+((high+1)>>1);
    }
}
