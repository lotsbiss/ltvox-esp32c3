// Advance a complete tile through each decoder layer. aw.norm and aw.skip
// retain only the 2*g previous normalized contexts and g previous skip rows.
// In each layer k is the absolute input timestep of slot zero in this window.
// Compute per-frame relative features once, then visit projection panels
// in model order. The cached token product is panel-local and survives
// temporal block boundaries. The token dot is reused across frames of the same phone.
void wide_relative(int tm,int& phone,int nw,int origin,Wide& s){
    const auto& m=*aw.net;
    const auto& p=m.proj;
    const int count=imin(nw,aw.total-tm);
    if(count<=0)return;
    preload_panel(p.w,m.width,imin(PANEL,p.o),1);
    const int first=phone;
    auto* hidden=s.start_hidden();
    auto* item=s.dec.slots+4;
    int ids[Wide::W];
    for(int i=0;i<count;++i){
        const int k=tm+i;
        while(phone+1<aw.count && aw.seq[phone+1].time.start<=k+origin)++phone;
        ids[i]=phone;
        aw.relative(phone,k+origin,aw.work->vec);
        hidden[i].pack(aw.work->vec,24);
    }
    for(int j=0;j<p.o;j+=PANEL){
        const int width=imin(PANEL,p.o-j);
        const B* w=p.w+j*p.n;
        const B* pos=w+width*m.width;
        const B* token_tile=s3_pack(w,m.width,width,1,false);
        const B* pos_tile=s3_pack(pos,24,width,1,true);
        if(j+width<p.o)preload_panel(p.w+(j+width)*p.n,m.width,imin(PANEL,p.o-j-width),1);
        I* cached=aw.cached+j;
        int prev=first;
        for(int u=0;u<count;u+=4){
            I z[4*PANEL];
            View v[4];
            const int end=imin(4,count-u);
            for(int a=0;a<end;++a)v[a]=hidden[u+a].view();
            s3_rows(z,v,pos,pos_tile,24,width,end);
            for(int a=0;a<end;++a){
                const int i=u+a;
                const auto st=aw.seq[ids[i]].state.view();
                if(ids[i]!=prev || !(tm+i))
                    s3_rows(cached,&st,w,token_tile,m.width,width,1);
                prev=ids[i];
                batch_finish24<2>(s.row(i)+j,width,p.bias+j,p.scale+j,cached,z+a*PANEL,nullptr,
                                  st.scale,hidden[i].scale,0);
            }
        }
    }
    for(int i=0;i<count;++i)item[i].pack(s.row(i),144);
}

void wide_step(int tm,int& phone,int nw,int origin){
    ch8_service();
    auto& s=Wide::acquire();
    s.start_decoder();
    const auto& m=*aw.net;
    const int n=aw.total;
    wide_relative(tm,phone,nw,origin,s);
    auto* item=s.dec.slots+4;
    int k=tm,off=0;
    for(int b=0;b<m.blocks;++b){
        const auto& block=m.dec[b];
        const int g=block.gap;
        auto* skip=s.dec.slots+(4-g);
        auto* norm=s.start_norm();
        for(int u=0;u<g;++u)skip[u]=tm?aw.skip[off+u]:aw.zero;
        for(int u=0;u<2*g;++u)norm[u]=tm?aw.norm[2*off+u]:aw.zero;
#if defined(CH8_C3_NORM) && defined(CH8_C3_STAGED)
        const bool fast=WidePost::prepare(block.norm,s.row(0));
#endif
        for(int u=0;u<nw;++u){
            if(k+u>=0 && k+u<n){
#if defined(CH8_C3_NORM) && defined(CH8_C3_STAGED)
                if(fast && U(item[u].scale)<=ONE && !item[u].z)
                    WidePost::norm(block.norm.beta,s.row(0),item[u],norm[2*g+u],s.row(1));
                else
#endif
                    aw.normalize(block.norm,item[u],norm[2*g+u]);
            }else{
                skip[g+u]=aw.zero;
                norm[2*g+u]=aw.zero;
            }
        }
        // Both histories must survive the in-place output and scratch reuse.
        for(int u=0;u<g;++u)aw.skip[off+u]=skip[nw+u];
        for(int u=0;u<2*g;++u)aw.norm[2*off+u]=norm[nw+u];
        k-=g;
        const int lo=imax(0,-k),hi=imin(nw,n-k);
        if(lo<hi){
            s.residual(block,hi-lo,lo);
            for(int u=hi-1;u>=lo;--u){
#if defined(CH8_C3_NORM) && defined(CH8_C3_STAGED)
                WidePost::add(item[u],s.row(u-lo),144,skip[u].view());
#else
                batch_add24(s.row(u-lo),skip[u].view(),144);
                item[u].pack(s.row(u-lo),144);
#endif
            }
        }
        off+=g;
    }
    // Compute the head in bulk, then commit individual raw frames to the
    // existing prosody ring in their original order.
    const int lo=imax(0,-k),hi=imin(nw,n-k);
    if(lo<hi){
        auto* norm=s.start_norm();
#if defined(CH8_C3_NORM) && defined(CH8_C3_STAGED)
        const bool fast=WidePost::prepare(m.decnorm,s.row(0));
#endif
        for(int u=lo;u<hi;++u){
#if defined(CH8_C3_NORM) && defined(CH8_C3_STAGED)
            if(fast && U(item[u].scale)<=ONE && !item[u].z)
                WidePost::norm(m.decnorm.beta,s.row(0),item[u],norm[u-lo],s.row(1));
            else
#endif
                aw.normalize(m.decnorm,item[u],norm[u-lo]);
            s.inputs[0][u-lo]=norm[u-lo].view();
        }
        s.lower(m.head,hi-lo);
    }
}
