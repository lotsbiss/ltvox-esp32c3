// Lossless joint spelling/phone tokens, restart every 32 words.
// Compare the first three letters against a compact key index in Flash.
// The only state across tokens is the current spelling and pronunciation.
int Lex::english(const char* word,B* out)const{
    const I blocks=le32(eng),tablen=le32(eng+4),slots=le32(eng+8);
    const B* tab=eng+12;
    const B* dict=tab+tablen;
    const B* keys=dict+slots;
    const B* offsets=keys+2*blocks;
    const B* stream=offsets+3*(blocks+1);
    const auto offset=[&](I b){const B* v=offsets+3*b;return I(le16(v))|(I(v[2])<<16);};
    I key=0;
    for(int i=0;i<3&&word[i];++i)
        key|=I(word[i]=='\''?1:word[i]-'a'+2)<<(10-i*5);
    auto probe=[&](I b,bool first)->int{
        const I lo=offset(b),hi=offset(b+1);
        if(lo>=hi||hi>size_t(last-stream)-2)return -2;
        const B* p=stream+lo;
        const B* end=stream+hi;
        unsigned bit=0;
        char name[34];
        int wa=0,pa=0;
        while(p<end){
            // The section includes two zero guard bytes for the last read.
            const I data=(I(p[0])<<16)|(I(p[1])<<8)|p[2];
            const I window=(data>>(9-bit))&32767;
            I item=le16(tab+2*(window>>6));
            if(item&0x8000){
                const I len=1+((item>>12)&7);
                if(len>6)return -2;
                const I ix=(item&4095)+((window&63)>>(6-len));
                if(2*ix>=tablen)return -2;
                item=le16(tab+2*ix);
            }
            const I used=item>>11,slot=(item&2047)*8;
            if(!used||used>15||slot>=slots)return -2;
            bit+=used;p+=bit>>3;bit&=7;
            if(p>end||(p==end&&bit))return -2;
            const B* t=dict+slot;
            const int a=t[0],c=t[1];
            if(a>=128){
                name[wa]=0;
                int j=0;while(name[j]&&name[j]==word[j])++j;
                if(name[j]==word[j])return pa;
                if(name[j]>word[j])return -1;
                if(first||a==255)return 0;
                if(a-128>wa||c>pa)return -2;
                wa=a-128;pa=c;
            }else{
                if(a>3||c>3||wa+a>33||pa+c>48)return -2;
                for(int i=0;i<a;++i)name[wa++]=char(t[2+i]);
                for(int i=0;i<c;++i)out[pa++]=t[5+i];
            }
        }
        return -2;
    };
    I a=0,b=blocks;
    while(a<b){
        const I mid=(a+b)>>1;
        const I head=le16(keys+mid*2);
        if(head!=key){if(head>key)b=mid;else a=mid+1;continue;}
        const int k=probe(mid,true);
        if(k>0)return k;
        if(k==-2)return -1;
        if(k<0)b=mid;else a=mid+1;
    }
    if(!a)return 0;
    const int k=probe(a-1,false);
    return k==-2?-1:big(k,0);
}
static int eid(int x){return x<24?x+4:x==32?43:x==47?44:28+(x-24)/3;}
static int stress(int x){return x<24?0:(x-24)%3+1;}
bool Front::spell(char ch){
    if(ch<'a'||ch>'z')return true;
    if(nw>=EN_MAX){b.err=-4;return false;}
    Token& t=words[nw++];t.word[0]=':';t.word[1]=ch;t.word[2]=0;t.n=0;t.stop=0;
    const B* v=ABC+8*(ch-'a');
    while(t.n<8&&v[t.n]!=255){t.ph[t.n]=v[t.n];++t.n;}
    t.spelled=true;t.func=false;return true;
}
bool Front::addtoken(const C* s,int l,bool camel){
    if(l<1)return true;
    if(nw>=EN_MAX){b.err=-4;return false;}
    Token& w=words[nw];
    bool upper=true;
    int k=0;
    if(l<=32){
        for(int j=0;j<l;j++){w.word[j]=lower(s[j]);if(s[j]>='a'&&s[j]<='z')upper=false;}
        w.word[l]=0;
        k=dict.english(w.word,w.ph);
        if(k<0){b.err=-3;return false;}
        bool special=wordset(w.word,ACR)||(upper&&l==1&&s[0]=='A')||
            (upper&&l>1&&l<=4&&!wordset(w.word,LEX)&&(!k||wordset(w.word,"uk|us|it|eu|usa|cd|ny|ai|ad|hp|diy|dvd|am|pm")));
        if(k&&(!special||wordset(w.word,LEX)||wordset(w.word,CUSTOM))){
            w.spelled=false;w.func=wordset(w.word,FUNCS);w.stop=0;w.n=B(k);nw++;return true;
        }
        if(special)camel=false;
    }
    if(camel&&!has(s,l,u'\'')){
        int a=0;
        for(int i=1;i<l;i++){
            if(s[i]>='A'&&s[i]<='Z'&&(s[i-1]>='a'||(i+1<l&&s[i+1]>='a'))){
                if(!addtoken(s+a,i-a,false))return false;
                a=i;
            }
        }
        if(a)return addtoken(s+a,l-a,false);
    }
    if(!k&&(l>32||(!wordset(w.word,ACR)&&(l>4||!upper))))b.stats.spelled++;
    for(int i=0;i<l;i++)if(!spell(lower(s[i])))return false;
    return true;
}
template<class... T> static void assign(Token& w,T... args){
    const B p[]={B(args)...};w.n=B(sizeof...(T));memcpy(w.ph,p,sizeof(p));
}
bool Front::en(const C* s,int n){
    nw=0;
    bool yesterday=false;
    for(int i=0;i<n;){
        C c=s[i];
        if(latin(c)){
            int j=i+1;
            while(j<n&&(latin(s[j])||(s[j]==u'\''&&j+1<n&&latin(s[j+1]))))j++;
            if(!addtoken(s+i,j-i,true))return false;
            if(nw&&eq(words[nw-1].word,"yesterday"))yesterday=true;
            i=j;
        }else{
            char m=c==u'。'?'.':c==u'、'?',':c<128?char(c):0;
            if(nw&&m&&in(m,".,:;!?")&&(!words[nw-1].stop||m=='!'||m=='?'))words[nw-1].stop=m;
            ++i;
        }
    }
    if(!nw){b.err=-5;return false;}
    for(int i=0;i<nw;i++){
        Token& w=words[i];if(w.spelled||wordset(w.word,CUSTOM))continue;
        const char* k=w.word;bool end=w.stop||i+1==nw;
        const char* prev=i&&!words[i-1].stop?words[i-1].word:"";const char* nxt=end?"":words[i+1].word;
        bool v=!end&&words[i+1].ph[0]>=24;
        if(eq(k,"a")&&(end||wordset(prev,"letter|capital|type|press|key|plan|grade")))assign(w,48);
        else if(eq(k,"the")&&v)assign(w,3,56);
        else if(eq(k,"to")&&!end&&!v)assign(w,17,32);
        else if(eq(k,"for")&&!end)assign(w,4,47);
        else if(eq(k,"of")&&!end)assign(w,32,19);
        else if(eq(k,"was")&&!end)assign(w,20,32,22);
        else if(eq(k,"can")&&!end&&wordset(prev,"i|we|they|you|she|he|it|who"))assign(w,8,32,11);
        else if(eq(k,"and")&&(!*prev||end))assign(w,27,11,2);
        else if(eq(k,"read")&&eq(nxt,"me"))assign(w,14,54,2);
        else if(eq(k,"read")&&(wordset(prev,"already|has|have|had|just|i've|we've")||yesterday))assign(w,14,42,2);
        else if(eq(k,"live")&&(wordset(nxt,"music|show|concert|broadcast|stream|video|performance|recording")||wordset(prev,"go|going|watch")))assign(w,9,39,19);
        else if(eq(k,"record")&&wordset(prev,"the|a|my|your|new|his|our|her|world"))assign(w,14,42,8,47,2);
        else if(eq(k,"close"))assign(w,8,9,57,(wordset(nxt,"to|by|enough|together|friends")||(end&&wordset(prev,"too|very|so|pretty|quite|come|stay")))?15:22);
        else if(eq(k,"use"))assign(w,21,66,wordset(prev,"of|in|for|the|no|good|its")?15:22);
        else if(eq(k,"wind"))assign(w,20,wordset(nxt,"up|the|down")?39:51,11,2);
        else if(eq(k,"lives")&&wordset(prev,"their|our|your|many"))assign(w,9,39,19,22);
        else if(eq(k,"lead"))assign(w,9,wordset(nxt,"pencil|pipe|paint|weight")?42:54,2);
        else if(eq(k,"minute")&&eq(nxt,"detail"))assign(w,10,41,11,66,17);
        else if(eq(k,"present")&&wordset(prev,"to|please|will|can|could"))assign(w,13,14,53,22,42,11,17);
        else if(eq(k,"bow"))assign(w,0,wordset(prev,"take|to|a")&&!wordset(nxt,"tie|and")?36:57);
        else if(eq(k,"second")&&eq(nxt,"hand"))assign(w,15,42,8,32,11,2);
    }
    int left=0,end=0;
    for(int i=0;i<nw;i++){
        if(i==end){left=i;do{end++;}while(end<nw&&!words[end-1].stop);}
        const Token& w=words[i];int l=w.n;
        const char mark=words[end-1].stop?words[end-1].stop:'.';
        int vc=0;for(int j=0;j<l;j++)vc+=w.ph[j]>=24;
        for(int j=0;j<l;j++){
            int v=-1,score=255;
            for(int k=0;k<l;k++)if(w.ph[k]>=24){
                int err=k<j?2*(j-k)+1:2*(k-j);
                if(err<score){score=err;v=k;}
            }
            int id=eid(w.ph[j]),tn=stress(w.ph[j]);if(!tn)tn=v>j?4:5;
            H* a=b.add(id,tn);if(!a)return false;
            a[id-4]=Q;
            if(v>=0){
                a[41+eid(w.ph[v])-28]=Q;a[57+stress(w.ph[v])]=Q;
                a[61]=fl(v<j);a[62]=fl(v==j);a[63]=fl(v>j);
            }
            a[64]=fl(!j);a[65]=fl(j==l-1);a[66]=frac(j,big(l-1,1));a[67]=unit(l,7);a[68]=unit(vc,3);
            a[69]=fl(w.func);a[70]=fl(w.spelled);a[71]=fl(nw==1);
            a[72]=fl(i==left);a[73]=fl(i==end-1);a[74]=unit(i-left,4);a[75]=unit(end-i-1,4);
            a[76]=frac(i-left,big(end-1-left,1));a[77]=frac(i,big(nw-1,1));a[78]=unit(end-left,12);
            a[79]=fl(mark=='?');a[80]=fl(mark=='!');a[81]=fl(in(mark,",:;"));a[82]=fl(end==nw);a[83]=fl(!left);
            a[84]=fl(i+1<nw&&words[i+1].func);a[85]=fl(i&&words[i-1].func);a[86]=fl(i+1==nw&&j+1==l);
            for(int k=0;k<17;k++)a[87+k]=fl(CLASSMASK[id]&(1u<<k));
        }
        if(w.stop&&i+1<nw){
            H* a=b.add(3,0);if(!a)return false;
            a[79]=fl(mark=='?');a[80]=fl(mark=='!');a[81]=fl(in(mark,",:;"));a[82]=Q;a[83]=fl(in(mark,".!?;"));
        }
    }
    if(!b.add(2,0))return false;
    int last=b.part->n-1;
    for(int j=79;j<82;++j){b.rows[0].a[j]=b.rows[1].a[j];b.rows[last].a[j]=b.rows[last-1].a[j];}
    return true;
}
