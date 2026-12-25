// Hybrid payload: repeated (length, mode, payload length, payload) records.
uint64_t word64(const char* p){uint64_t x=0;for(int j=0;j<8;j++)x|=uint64_t(ubyte(p[j]))<<(8*j);return x;}
uint64_t next64(uint64_t x){x^=x<<13;x^=x>>7;x^=x<<17;return x;}
uint64_t mix64(uint64_t x){x=(x^(x>>30))*0xbf58476d1ce4e5b9ULL;x=(x^(x>>27))*0x94d049bb133111ebULL;return x^(x>>31);}
uint64_t unmix64(uint64_t x){x^=x>>31^x>>62;x*=0x319642b2d24d8ec3ULL;x^=x>>27^x>>54;x*=0x96de1b173f119089ULL;x^=x>>30^x>>60;return x;}
char generated(unsigned mode,uint64_t& state,size_t j){unsigned w=mode==3||mode==4?4:8;if(j&&j%w==0){if(mode==3)state=step(uint32_t(state));else if(mode==4)state=uint32_t(state*1664525u+1013904223u);else if(mode==5)state=next64(state);else state+=0x9e3779b97f4a7c15ULL;}return char((mode==6?mix64(state):state)>>(8*(j%w)));}
// Modes 11-18: 64-bit sequences, little/big endian pairs.
uint64_t seqword(const char* p,bool be){uint64_t v=0;for(unsigned j=0;j<8;++j)v|=uint64_t(ubyte(p[j]))<<(8*(be?7-j:j));return v;}
void seqadvance(unsigned type,uint64_t& a,uint64_t& b,uint64_t c){
 if(type==0){uint64_t t=a+b;a=b;b=t;}
 else if(type==1){a+=b;b+=c;}
 else if(type==2){a^=b;}
 else {a=a*6364136223846793005ULL+1442695040888963407ULL;}
}
string hybrid(const B& src,int n,int level,bool advanced=false){
 ostringstream out(ios::binary);size_t pos=0,literal=0;const size_t end=n;
 auto record=[&](size_t len,unsigned mode,const string& payload){put(out,len);put(out,mode);put(out,payload.size());write(out,payload.data(),payload.size());};
 auto flush=[&](size_t e){if(e==literal)return;size_t len=e-literal;B buf(LZ4_compressBound(int(len)));int z=LZ4_compress_HC(src.data()+literal,buf.data(),int(len),int(buf.size()),max(3,level));if(z>0&&size_t(z)<len)record(len,7,string(buf.data(),z));else record(len,0,string(src.data()+literal,len));};
 while(pos+32<=end){size_t best=0;unsigned mode=0;string payload;
 auto offer=[&](size_t len,unsigned m,string p){if(len>=32&&len>p.size()+12&&len-p.size()>best-payload.size()){best=len;mode=m;payload=move(p);}};
 size_t k=1;while(pos+k<end&&src[pos+k]==src[pos])++k;offer(k,1,string(1,src[pos]));
 unsigned d=(ubyte(src[pos+1])-ubyte(src[pos]))&255;k=2;while(pos+k<end&&ubyte(src[pos+k])==((ubyte(src[pos])+k*d)&255))++k;offer(k,2,string{src[pos],char(d)});
 if(advanced){
 if(pos+8<=end){uint32_t a=word(src.data()+pos),d=word(src.data()+pos+4)-a;size_t len=0;uint32_t v=a;while(pos+len<end&&ubyte(src[pos+len])==((v>>(8*(len%4)))&255)){++len;if(len%4==0)v+=d;}string p;for(auto x:{a,d})for(unsigned j=0;j<4;++j)p+=char(x>>(8*j));offer(len,10,p);}

 if(pos+32<=end){for(unsigned m=11;m<=18;++m){bool be=(m-11)%2;unsigned type=(m-11)/2;uint64_t a=seqword(src.data()+pos,be),second=seqword(src.data()+pos+8,be),third=seqword(src.data()+pos+16,be);uint64_t b=type==0?second:type==1?second-a:type==2?second^a:0,c=type==1?third-second-b:0;uint64_t v=a,d=b;size_t len=0;while(pos+len<end&&ubyte(src[pos+len])==((v>>(8*(be?7-len%8:len%8)))&255)){++len;if(len%8==0)seqadvance(type,v,d,c);}if(len>=32){string p;for(auto x:{a,b,c})for(unsigned j=0;j<8;++j)p+=char(x>>(8*j));p.resize(type==1?24:type==3?8:16);offer(len,m,p);}}}
 // Probe embedded periods with a bounded prefix filter before extending.
 for(size_t period=2;period<=size_t(level)*16 && pos+period+16<=end;++period){
 if(!equal(src.begin()+pos,src.begin()+pos+16,src.begin()+pos+period))continue;
 size_t len=period+16;while(pos+len<end&&src[pos+len]==src[pos+len-period])++len;
 if(len>=period*2)offer(len,8,string(src.data()+pos,period));
 }
 // Second finite difference modulo 256 (quadratic byte sequence).
 unsigned a=ubyte(src[pos]),b=(ubyte(src[pos+1])-a)&255,c=(ubyte(src[pos+2])-ubyte(src[pos+1])-b)&255;
 if(c){size_t len=0;unsigned v=a,diff=b;while(pos+len<end&&ubyte(src[pos+len])==v){++len;v=(v+diff)&255;diff=(diff+c)&255;}offer(len,9,string{char(a),char(b),char(c)});}
 }
 for(unsigned m=3;m<=6;m++){size_t w=m<=4?4:8;uint64_t initial=w==4?word(src.data()+pos):word64(src.data()+pos);if(m==6)initial=unmix64(initial);uint64_t state=initial;k=0;vector<pair<size_t,char>> fixes;size_t good=0,goodfix=0;while(pos+k<end){char v=generated(m,state,k);if(v!=src[pos+k]){if(k<16||fixes.size()>=size_t(level)*16||fixes.size()+1>(k+1)/32)break;fixes.emplace_back(k,src[pos+k]);}else{good=k+1;goodfix=fixes.size();}++k;}if(good>=32){ostringstream p(ios::binary);for(size_t j=0;j<w;j++)p.put(char(initial>>(8*j)));put(p,goodfix);size_t prev=0;for(size_t j=0;j<goodfix;j++){put(p,fixes[j].first-prev);p.put(fixes[j].second);prev=fixes[j].first+1;}offer(good,m,p.str());}}
 if(best){flush(pos);record(best,mode,payload);pos+=best;literal=pos;}else ++pos;
 }flush(end);return out.str();}
void unhybrid(const B& src,size_t z,B& dst,size_t n){istringstream in(string(src.data(),z),ios::binary);size_t pos=0;while(pos<n){auto len=get(in),mode=get(in),size=get(in);if(!len||len>n-pos||size>z||mode>18)fail("Invalid hybrid record");string p(size,'\0');read(in,p.data(),p.size());char* d=dst.data()+pos;if(mode==0){if(size!=len)fail("Invalid literal");copy(p.begin(),p.end(),d);}else if(mode==8){if(!size||size>=len)fail("Invalid period");for(size_t j=0;j<len;j++)d[j]=p[j%size];}else if(mode>=11){unsigned type=(mode-11)/2;bool be=(mode-11)%2;if(size!=(type==1?24u:type==3?8u:16u))fail("Invalid 64-bit sequence");uint64_t a=word64(p.data()),b=size>=16?word64(p.data()+8):0,c=size==24?word64(p.data()+16):0;for(size_t j=0;j<len;++j){d[j]=char(a>>(8*(be?7-j%8:j%8)));if(j%8==7)seqadvance(type,a,b,c);}}else if(mode==10){if(size!=8)fail("Invalid word sequence");uint32_t v=word(p.data()),delta=word(p.data()+4);for(size_t j=0;j<len;++j){d[j]=char(v>>(8*(j%4)));if(j%4==3)v+=delta;}}else if(mode==9){if(size!=3)fail("Invalid quadratic");unsigned v=ubyte(p[0]),delta=ubyte(p[1]);for(size_t j=0;j<len;j++){d[j]=char(v);v=(v+delta)&255;delta=(delta+ubyte(p[2]))&255;}}else if(mode==7){if(!size||LZ4_decompress_safe(p.data(),d,int(size),int(len))!=int(len))fail("Invalid hybrid LZ4");}else if(mode<=2){if(size!=mode)fail("Invalid sequence");for(size_t j=0;j<len;j++)d[j]=char(ubyte(p[0])+j*(mode==2?ubyte(p[1]):0));}else{size_t w=mode<=4?4:8;if(size<=w)fail("Invalid PRNG");uint64_t state=w==4?word(p.data()):word64(p.data());for(size_t j=0;j<len;j++)d[j]=generated(unsigned(mode),state,j);istringstream f(p.substr(w),ios::binary);auto count=get(f);if(count>len)fail("Invalid corrections");size_t prev=0;while(count--){auto gap=get(f);if(prev>=len||gap>=len-prev)fail("Invalid correction offset");prev+=gap;read(f,d+prev,1);++prev;}if(f.peek()!=EOF)fail("Extra corrections");}pos+=len;}if(in.peek()!=EOF)fail("Extra hybrid records");}
