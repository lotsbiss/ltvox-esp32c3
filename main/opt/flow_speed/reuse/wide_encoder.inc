    // Each block needs its two halo regions. Before overwriting the old
    // tokens retain all normalized rows that the next block will consume.
    void wide_encoder_layer(const Residual& m){
        auto& s=Wide::acquire();
        new(&encoder_sums) Wide::Sums;
        const int g=m.gap,d=m.norm.n;
        for(int base=0;base<count;base+=Wide::W){
            const int n=imin(Wide::W,count-base);
            auto* normalized=s.start_norm();
            if(base)for(int j=0;j<2*g;++j)normalized[j]=skip[j];
            for(int j=base?2*g:0;j<n+2*g;++j){
                const int pos=base+j-g;
                if(pos<0 || pos>=count)normalized[j]=zero;
                else normalize(m.norm,seq[pos].state,normalized[j]);
            }
            // AcousticWork::skip is dormant during the encoder. Keep only
            // the next context there while the affine overwrites its inputs.
            if(base+n<count)
                for(int j=0;j<2*g;++j)skip[j]=normalized[n+j];
            s.residual(m,n,0,&encoder_sums);
            for(int i=0;i<n;++i){
                auto& row=seq[base+i].state;
                batch_add24(s.row(i),row.view(),d);
                row.pack(s.row(i),d);
            }
        }
        // The encoder heads and the next decoder start with fresh rows.
        new(&norm) NormHistory;
    }
