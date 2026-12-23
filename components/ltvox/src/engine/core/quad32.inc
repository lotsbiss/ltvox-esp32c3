// Four consecutive time positions reuse each panel. QuadPlan implementations
// share this ABI. Each output row has PANEL entries, including tail panels.
#if !defined(CH8_C3_PACK)
template<int Max> struct QuadPlan {
    void prep(const View* rows,int k){
        (void)rows;(void)k;
    }
    void run(I* out,const View* rows,const B* w,int k,int n)const{
        if(packed_front(out,rows,w,k,n,4))return;
        for(int i=0;i<2;++i){
            I* a=out+2*i*PANEL;
            dotpair24(a,a+PANEL,rows[2*i].x,rows[2*i+1].x,w,k,n);
        }
    }
};
#endif
template<int Ways> struct Affine4Scratch {
    QuadPlan<160> plans[Ways];
    I tmp[Ways][4*PANEL];
};
template<int Ways,size_t OutN> static __attribute__((noinline))
void affine4(const Affine& m,I (&dst)[4][OutN],const View* a,
             Affine4Scratch<Ways>& scratch,const View* b=nullptr,const View* c=nullptr){
    const int k=m.n/Ways;
    auto& plans=scratch.plans;
    auto& tmp=scratch.tmp;
    plans[0].prep(a,k);
    if constexpr(Ways==3){plans[1].prep(b,k);plans[2].prep(c,k);}
    for(int j=0;j<m.o;j+=PANEL){
        auto w=m.w+j*m.n;
        int n=imin(PANEL,m.o-j);
        plans[0].run(tmp[0],a,w,k,n);
        if constexpr(Ways==3){
            plans[1].run(tmp[1],b,w+k*n,k,n);
            plans[2].run(tmp[2],c,w+2*k*n,k,n);
        }
        for(int i=0;i<4;++i){
            int z=i*PANEL;
            if constexpr(Ways==3)
                batch_finish24<3>(dst[i]+j,n,m.bias+j,m.scale+j,tmp[0]+z,tmp[1]+z,tmp[2]+z,
                                   a[i].scale,b[i].scale,c[i].scale);
            else
                batch_finish24<1>(dst[i]+j,n,m.bias+j,m.scale+j,tmp[0]+z,nullptr,nullptr,a[i].scale,0,0);
        }
    }
}

// Other configurations still have standalone four-row call sites.
template<int Ways,size_t OutN> static inline
void affine4(const Affine& m,I (&dst)[4][OutN],const View* a,
             const View* b=nullptr,const View* c=nullptr){
    Affine4Scratch<Ways> scratch;
    affine4<Ways>(m,dst,a,scratch,b,c);
}
