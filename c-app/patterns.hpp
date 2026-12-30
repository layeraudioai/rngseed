// RNG v24: self-contained lossless reconstruction scripts, or explicitly
// supplied dictionary bytes. One SHA-256 digest, no duplicated envelope.
#pragma once
#include <cstring>
namespace pat {
constexpr size_t WINDOW=16u*1024*1024, DICT_MAX=32u*1024*1024;
constexpr size_t TABLE_MAX=4096, TABLE_BYTES=2u*1024*1024, TILE_MAX=4096;
constexpr size_t HASH_BITS=19, HASH_SIZE=1u<<HASH_BITS;
enum Code { LITERAL,FILL,RAMP,QUAD,TILE,XOR32,LCG32,COUNTER,SPLIT64,
            BACKREF,EXTERNAL,DEFINE,REFERENCE,SEQ64,XOR64,ALPHABET };
size_t vsize(uint64_t x){size_t n=1;while(x>=128){x>>=7;++n;}return n;}
void appendv(string& s,uint64_t v){while(v>=128){s+=char((v&127)|128);v>>=7;}s+=char(v);}
void record(string& s,size_t n,unsigned op,const string& p){
 appendv(s,uint64_t(n)*16+op);s+=p;
}
uint64_t loadword(const char* p,unsigned width,bool be){
 uint64_t v=0;for(unsigned j=0;j<width;++j)v|=uint64_t(ubyte(p[j]))<<(8*(be?width-1-j:j));return v;
}
void appendword(string& s,uint64_t x,unsigned w){for(unsigned i=0;i<w;++i)s+=char(x>>(8*i));}
uint64_t readword(istream& in,unsigned w){char b[8];read(in,b,w);return loadword(b,w,false);}
uint64_t maskword(unsigned w){return w==8?UINT64_MAX:((uint64_t(1)<<(8*w))-1);}
size_t anchor_hash(const char* p){auto x=word64(p);x^=x>>33;x*=0xff51afd7ed558ccdULL;x^=x>>33;return size_t(x);}
size_t slot(const char* p){return anchor_hash(p)&(HASH_SIZE-1);}
Sha256::Digest hashbytes(const B& b){Sha256 h;h.add(b.data(),b.size());return h.finish();}
B dictionary(const fs::path& p,bool* smart=nullptr);
struct PatternTable{
 vector<string> tiles;size_t bytes=0;unordered_map<string,size_t> ids;
 bool room(size_t n) const{return tiles.size()<TABLE_MAX&&n<=TILE_MAX&&bytes+n<=TABLE_BYTES;}
 size_t add(string t){if(t.empty()||!room(t.size()))fail("Pattern table limit exceeded");
  size_t id=tiles.size();bytes+=t.size();ids.emplace(t,id);tiles.push_back(move(t));return id;}
};
size_t match(const char* a,size_t an,const char* b,size_t bn){
 size_t n=min(an,bn),k=0;
 while(k+8<=n&&word64(a+k)==word64(b+k))k+=8;
 while(k<n&&a[k]==b[k])++k;
 return k;
}
void sequence(unsigned type,uint64_t& a,uint64_t& b,uint64_t c){
 if(type==0){uint64_t t=a+b;a=b;b=t;}
 else if(type==1){a+=b;b+=c;}
 else if(type==2){a^=b;}
 else a=a*6364136223846793005ULL+1442695040888963407ULL;
}
// Small-seed standard engines. Their algorithm and integer output are portable;
// byte order is explicit. No claim to recover arbitrary PRNGs or arbitrary seeds.
template<class Engine,class F> bool seeded(uint32_t seed,unsigned w,bool be,size_t n,F emit){
 Engine engine(seed);size_t pos=0;
 while(pos<n){uint64_t x=engine();for(unsigned j=0;j<w&&pos<n;++j){if(!emit(pos++,char(x>>(8*(be?w-1-j:j)))))return false;}}
 return true;
}
template<class F> bool seeded_schema(unsigned spec,uint32_t seed,size_t n,F emit){
 switch(spec/2){
  case 4:return seeded<mt19937>(seed,4,spec&1,n,emit);
  case 5:return seeded<mt19937_64>(seed,8,spec&1,n,emit);
  case 6:return seeded<minstd_rand>(seed,4,spec&1,n,emit);
  default:fail("Unknown seeded RNG schema");
 }
 return false;
}
// Decode a single bounded window. Every reference is range-checked.
B expand(const string& script,size_t n,const B& dict){
 istringstream f(script,ios::binary);B out(n);PatternTable table;size_t pos=0;
 while(pos<n){
  auto tag=get(f),len64=tag/16;unsigned op=unsigned(tag%16);
  if(!len64||len64>n-pos)fail("Invalid pattern record length");
  size_t len=size_t(len64);char* d=out.data()+pos;
  if(op==LITERAL)read(f,d,len);
  else if(op==FILL||op==RAMP||op==QUAD){
   int a=f.get(),v=op>=RAMP?f.get():0,q=op==QUAD?f.get():0;
   if(a<0||v<0||q<0)fail("Truncated byte recipe");
   for(size_t k=0;k<len;++k){d[k]=char(a);a=(a+v)&255;v=(v+q)&255;}
  }else if(op==TILE||op==DEFINE||op==REFERENCE){
   string t;
   if(op==REFERENCE){auto id=get(f);if(id>=table.tiles.size())fail("Invalid pattern ID");t=table.tiles[size_t(id)];}
   else{auto z=get(f);if(!z||z>len||z>65536||(op==DEFINE&&!table.room(size_t(z))))fail("Invalid tile length");
    t.resize(size_t(z));read(f,t.data(),t.size());if(op==DEFINE)table.add(t);}
   for(size_t k=0;k<len;){size_t z=min(t.size(),len-k);memcpy(d+k,t.data(),z);k+=z;}
  }else if(op==BACKREF){
   auto dist=get(f);if(!dist||dist>pos)fail("Invalid pattern history offset");
   for(size_t k=0;k<len;++k)d[k]=out[pos+k-size_t(dist)];
  }else if(op==EXTERNAL){
   auto off=get(f);if(off>dict.size()||len>dict.size()-off)fail("Invalid dictionary reference");
   memcpy(d,dict.data()+size_t(off),len);
  }else if(op==XOR32||op==LCG32||op==SPLIT64||op==XOR64){
   unsigned w=(op==XOR32||op==LCG32)?4:8;uint64_t a=readword(f,w);
   for(size_t k=0;k<len;){uint64_t x=op==SPLIT64?mix64(a):a;
    for(unsigned j=0;j<w&&k<len;++j)d[k++]=char(x>>(8*j));
    if(op==XOR32)a=step(uint32_t(a));else if(op==LCG32)a=uint32_t(a*1664525u+1013904223u);
    else if(op==XOR64)a=next64(a);else a+=0x9e3779b97f4a7c15ULL;
   }
  }else if(op==COUNTER||op==SEQ64){
   int spec=f.get();if(spec<0||(op==COUNTER&&spec>5)||(op==SEQ64&&spec>13))fail("Invalid sequence schema");
   if(op==SEQ64&&spec>=8){
    auto seed=get(f);if(seed>UINT32_MAX)fail("Invalid RNG seed");
    seeded_schema(unsigned(spec),uint32_t(seed),len,[&](size_t k,char c){d[k]=c;return true;});
    pos+=len;continue;
   }
   unsigned w=op==COUNTER?(2u<<(spec/2)):8;bool be=spec&1;unsigned type=unsigned(spec/2);
   uint64_t a=readword(f,w),b=op==SEQ64&&type==3?0:readword(f,w),c=op==SEQ64&&type==1?readword(f,w):0;
   for(size_t k=0;k<len;){for(unsigned j=0;j<w&&k<len;++j)d[k++]=char(a>>(8*(be?w-1-j:j)));
    if(op==COUNTER)a=(a+b)&maskword(w);else sequence(type,a,b,c);}
  }else if(op==ALPHABET){
   int z=f.get();if(z<2||z>16)fail("Invalid packed alphabet");
   string alphabet(size_t(z),'\0');read(f,alphabet.data(),alphabet.size());
   unsigned w=z<=2?1:z<=4?2:4,cur=0,bits=0;
   for(size_t k=0;k<len;++k){if(!bits){int x=f.get();if(x<0)fail("Truncated packed alphabet");cur=unsigned(x);bits=8;}
    unsigned x=cur&((1u<<w)-1);if(x>=unsigned(z))fail("Invalid packed symbol");d[k]=alphabet[x];cur>>=w;bits-=w;}
   if(cur)fail("Invalid packed alphabet padding");
  }else fail("Unknown pattern operation");
  pos+=len;
 }
 if(f.peek()!=EOF||f.bad())fail("Extra pattern records");
 return out;
}
// Full MPEG frame-lane transpose. Preserve everything, including padding and
// unrecognized prefix/suffix bytes. The payload is an arbitrary byte sequence.
B unframe(const B& encoded,size_t n){
 istringstream f(string(encoded.begin(),encoded.end()),ios::binary);
 auto pre=get(f),count=get(f);if(pre>n||count<8||count>n/16)fail("Invalid frame schema");
 vector<size_t> widths; widths.reserve(size_t(count));size_t sum=0,mx=0;
 for(uint64_t j=0;j<count;++j){auto w=get(f);if(w<4||w>4096||w>n-pre-sum)fail("Invalid frame width");
  widths.push_back(size_t(w));sum+=size_t(w);mx=max(mx,size_t(w));}
 if(uint64_t(mx)*count>uint64_t(n)*128)fail("Frame schema work limit exceeded");
 B output(n);read(f,output.data(),size_t(pre));
 vector<size_t> offsets;offsets.reserve(widths.size());size_t off=size_t(pre);
 for(auto w:widths){offsets.push_back(off);off+=w;}
 for(size_t lane=0;lane<mx;++lane)for(size_t j=0;j<widths.size();++j)if(lane<widths[j])read(f,output.data()+offsets[j]+lane,1);
 read(f,output.data()+off,n-off);if(f.peek()!=EOF||f.bad())fail("Extra frame schema bytes");
 return output;
}
#ifdef ENCODER
B frame(const B& b){
 size_t n=b.size(),p=0,start=0,best=0;vector<size_t> lengths;
 while(p+4<=n){
  size_t w=mp3frame(b.data()+p,n-p);
  if(!w||w>n-p||!mp3frame(b.data()+p+w,n-p-w)){++p;continue;}
  size_t begin=p;vector<size_t> trial;
  while(w&&w<=n-p){trial.push_back(w);p+=w;w=mp3frame(b.data()+p,n-p);}
  if(trial.size()>=8&&p-begin>best){start=begin;best=p-begin;lengths=move(trial);}
 }
 if(lengths.empty())return {};
 ostringstream out(ios::binary);put(out,start);put(out,lengths.size());
 size_t mx=0,off=start;vector<size_t> offsets;
 for(auto w:lengths){put(out,w);mx=max(mx,w);offsets.push_back(off);off+=w;}
 write(out,b.data(),start);
 for(size_t lane=0;lane<mx;++lane)for(size_t j=0;j<lengths.size();++j)if(lane<lengths[j])out.put(b[offsets[j]+lane]);
 write(out,b.data()+off,n-off);
 auto str=out.str();return B(str.begin(),str.end());
}
vector<unsigned> strides(const B& b){
 // Frequency of exact 4-byte anchor distances in a bounded sample.
 vector<uint32_t> positions(1u<<16);array<unsigned,4097> counts{};
 size_t n=min<size_t>(b.size(),1024*1024);
 for(size_t j=0;j+4<=n;j+=4){uint32_t x=word(b.data()+j);
  auto h=((x^(x>>16))*0x45d9f3bu)>>16;auto old=positions[h];positions[h]=uint32_t(j+1);
  if(old&&j>=old-1&&j-(old-1)>=8&&j-(old-1)<=4096&&word(b.data()+old-1)==x)
   ++counts[j-(old-1)];
 }
 vector<unsigned> out;
 for(unsigned k=0;k<2;++k){auto it=max_element(counts.begin()+8,counts.end());if(*it<8)break;out.push_back(unsigned(it-counts.begin()));*it=0;}
 return out;
}
struct Window {
 unsigned mode=0;B bytes;uint64_t raw=0;unsigned stride=0,delta=0;
 size_t size()const{return bytes.size()+vsize(bytes.size())+(mode?vsize(raw):0)+
  ((mode==2||mode==4)?vsize(stride)+1:0);}
};
void transform_offer(Window& win,const B& input,unsigned mode,unsigned stride,unsigned delta,int level,const Options& opt){
 if(input.empty())return;
 B compressed(ZSTD_compressBound(input.size()));auto z=ZSTD_compress(compressed.data(),compressed.size(),input.data(),input.size(),level>=12?12:5);
 auto offer=[&](B& buf,size_t size,unsigned m){
  if(!size||size>=win.size())return;
  buf.resize(size);Window c{m,move(buf),input.size(),stride,delta};if(c.size()<win.size())win=move(c);
 };
 if(!ZSTD_isError(z))offer(compressed,z,mode);
 if(level>=12&&opt.memory>=256){
  B lz(lzma_stream_buffer_bound(input.size()));size_t len=0;
  if(lzma_easy_buffer_encode(4,LZMA_CHECK_NONE,nullptr,reinterpret_cast<const uint8_t*>(input.data()),input.size(),reinterpret_cast<uint8_t*>(lz.data()),&len,lz.size())==LZMA_OK)
   offer(lz,len,mode+2);
 }
}
struct Recipe {
 string bytes;array<uint64_t,16> counts{};bool used_dict=false;
};
struct Hit{size_t n=0;unsigned op=0;string p;string definition;};
Recipe script(const B& src,int level,const B& dict,const vector<uint32_t>& external,bool fast=false){
 Recipe result;auto& out=result.bytes;out.reserve(src.size()/4);
 // Try bounded seed recovery for a complete window at high effort. Test
 // only a short exact prefix until a candidate matches, then verify every byte.
 if(!fast&&level>=16&&src.size()>=64&&word(src.data())!=word(src.data()+4)){
  uint32_t limit=level>=20?65536:4096;
  for(unsigned spec=8;spec<=13;++spec)for(uint32_t seed=0;seed<limit;++seed){
   auto same=[&](size_t k,char c){return src[k]==c;};
   if(!seeded_schema(spec,seed,16,same)||!seeded_schema(spec,seed,src.size(),same))continue;
   string q(1,char(spec));appendv(q,seed);record(out,src.size(),SEQ64,q);result.counts[SEQ64]=1;
   cerr<<"Exact seeded RNG schema "<<spec<<", seed "<<seed<<"\n";return result;
  }
 }
 PatternTable table;vector<uint32_t> history(HASH_SIZE);vector<uint32_t> tilehash(HASH_SIZE);
 const auto* data=src.data();size_t n=src.size(),pos=0,literal=0;
 auto flush=[&](size_t e){if(e>literal){appendv(out,uint64_t(e-literal)*16);out.append(data+literal,e-literal);++result.counts[LITERAL];}};
 auto remember=[&](size_t start,size_t end){for(size_t j=start;j<end&&j+8<=n;j+=(fast&&end-start>256?16:4))history[slot(data+j)]=uint32_t(j+1);};
 while(pos+8<=n){
  size_t rem=n-pos;const char* p=data+pos;Hit best;
  auto cost=[&](size_t len,size_t payload){return vsize(uint64_t(len)*16)+payload;};
  auto offer=[&](size_t len,unsigned op,string param,string def=string()){
   size_t c=cost(len,param.size());if(len<=c+2)return;
   size_t old=best.n?best.n-cost(best.n,best.p.size()):0;
   if(len-c>old)best={len,op,move(param),move(def)};
  };
  auto offerref=[&](size_t len,unsigned op,uint64_t v){if(len<12)return;string q;appendv(q,v);offer(len,op,move(q));};
  // Fast exact history and optional shared dictionary match.
  size_t h=slot(p);uint32_t old=history[h];
  if(old&&old-1<pos){size_t at=old-1,len=match(p,rem,data+at,n-at);offerref(len,BACKREF,pos-at);}
  if(!external.empty()){uint32_t ex=external[anchor_hash(p)&(external.size()-1)];if(ex&&ex-1<dict.size()){size_t at=ex-1;offerref(match(p,rem,dict.data()+at,dict.size()-at),EXTERNAL,at);}}
  // A numbered tile can also match a single nonadjacent occurrence.
  auto tid=tilehash[h];if(tid&&tid-1<table.tiles.size()){
   const auto& t=table.tiles[tid-1];size_t k=match(p,rem,t.data(),t.size());
   if(k==t.size()){while(k<rem&&p[k]==t[k%t.size()])++k;offerref(k,REFERENCE,tid-1);}
  }
  // Cheap finite-difference detection. Extend only exact prefixes.
  unsigned a=ubyte(p[0]),b=(ubyte(p[1])-a)&255,c=(ubyte(p[2])-ubyte(p[1])-b)&255;
  if(p[0]==p[1]&&p[0]==p[2]&&p[0]==p[3]){
   size_t k=4;while(k<rem&&p[k]==p[0])++k;offer(k,FILL,string(1,p[0]));
  }
  if(b&&ubyte(p[2])==((a+2*b)&255)&&ubyte(p[3])==((a+3*b)&255)){
   size_t k=4;while(k<rem&&ubyte(p[k])==((a+k*b)&255))++k;offer(k,RAMP,string{char(a),char(b)});
  }
  if(c&&ubyte(p[3])==((a+3*b+3*c)&255)&&ubyte(p[4])==((a+4*b+6*c)&255)){
   size_t k=0;unsigned x=a,d=b;while(k<rem&&ubyte(p[k])==x){++k;x=(x+d)&255;d=(d+c)&255;}
   if(k>=12)offer(k,QUAD,string{char(a),char(b),char(c)});
  }
  // Probe small periods and a selection of larger format-aligned tiles.
  // The hash matcher discovers arbitrary repeated substrings as well.
  if(best.n<rem&&(!fast||(best.n<32&&pos%4==0))){
   const size_t periods[]={2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,24,32,48,64,96,128,192,256,384,512,768,1024,1536,2048,4096};
   for(size_t period:periods){
    if(period>16&&(fast||level<6))break;
    if(period>16&&pos%4)continue;
    if(period+8>rem||word64(p)!=word64(p+period))continue;
    size_t k=period+match(p,rem-period,p+period,rem-period);
    if(k<2*period||k<12)continue;
    string t(p,period),q;auto id=table.ids.find(t);
    if(id!=table.ids.end()){appendv(q,id->second);offer(k,REFERENCE,move(q));}
    else{appendv(q,period);q+=t;if(table.room(period))offer(k,DEFINE,move(q),move(t));else offer(k,TILE,move(q));}
    if(k==rem&&period<=16)break;
   }
  }
  // Exact PRNG and word-counter schemas, checked using several full words.
  if(best.n<rem&&rem>=16&&(!fast||(best.n<64&&pos%4==0))){
   uint32_t x=word(p),y=word(p+4),z=word(p+8),w=word(p+12);
   for(unsigned op:{XOR32,LCG32}){
    auto next=[&](uint32_t v){return op==XOR32?step(v):uint32_t(v*1664525u+1013904223u);};
    if(next(x)!=y||next(y)!=z||next(z)!=w)continue;
    size_t k=0;uint32_t st=x;while(k+4<=rem&&word(p+k)==st){k+=4;st=next(st);}
    string q;appendword(q,x,4);offer(k,op,move(q));
   }
   for(unsigned width:{2u,4u,8u})if(rem>=4*width)for(unsigned be=0;be<2;++be){
    uint64_t mask=maskword(width),x0=loadword(p,width,be),d=(loadword(p+width,width,be)-x0)&mask;
    if(!d||loadword(p+2*width,width,be)!=((x0+2*d)&mask)||loadword(p+3*width,width,be)!=((x0+3*d)&mask))continue;
    size_t k=0;uint64_t st=x0;while(k+width<=rem&&loadword(p+k,width,be)==st){k+=width;st=(st+d)&mask;}
    string q(1,char((width==2?0:width==4?2:4)+be));appendword(q,x0,width);appendword(q,d,width);offer(k,COUNTER,move(q));
   }
   if(level>=6&&rem>=32){
    uint64_t x0=word64(p),y0=word64(p+8),z0=word64(p+16),w0=word64(p+24);
    for(unsigned op:{SPLIT64,XOR64}){
     uint64_t init=op==SPLIT64?unmix64(x0):x0;
     auto next=[&](uint64_t s){return op==SPLIT64?s+0x9e3779b97f4a7c15ULL:next64(s);};
     auto val=[&](uint64_t s){return op==SPLIT64?mix64(s):s;};
     if(val(next(init))!=y0||val(next(next(init)))!=z0||val(next(next(next(init))))!=w0)continue;
     size_t k=0;uint64_t st=init;while(k+8<=rem&&word64(p+k)==val(st)){k+=8;st=next(st);}
     string q;appendword(q,init,8);offer(k,op,move(q));
    }
    // Generalized 64-bit Fibonacci, second difference, alternating XOR and LCG.
    if(pos%4==0)for(unsigned be=0;be<2;++be)for(unsigned type=0;type<4;++type){
     uint64_t x=loadword(p,8,be),y=loadword(p+8,8,be),z=loadword(p+16,8,be);
     uint64_t b=type==0?y:type==1?y-x:type==2?y^x:0,c=type==1?z-y-b:0;
     uint64_t u=x,v=b;sequence(type,u,v,c);if(u!=y)continue;sequence(type,u,v,c);if(u!=z)continue;
     sequence(type,u,v,c);if(u!=loadword(p+24,8,be))continue;
     size_t k=0;u=x;v=b;while(k+8<=rem&&loadword(p+k,8,be)==u){k+=8;sequence(type,u,v,c);}
     string q(1,char(type*2+be));appendword(q,x,8);if(type!=3)appendword(q,b,8);if(type==1)appendword(q,c,8);
     if(k>=40)offer(k,SEQ64,move(q));
    }
   }
  }
  if(best.n){flush(pos);record(out,best.n,best.op,best.p);++result.counts[best.op];
   if(best.op==EXTERNAL)result.used_dict=true;
   if(best.op==DEFINE){size_t id=table.add(move(best.definition));const auto& t=table.tiles[id];if(t.size()>=8)tilehash[slot(t.data())]=uint32_t(id+1);}
   remember(pos,pos+best.n);pos+=best.n;literal=pos;
  }else{history[h]=uint32_t(pos+1);++pos;}
 }
 flush(n);
 if(out.size()>n+vsize(uint64_t(n)*16)){out.clear();appendv(out,uint64_t(n)*16);out.append(data,n);result.counts={};result.counts[LITERAL]=1;result.used_dict=false;}
 // Entire-window small-alphabet bit packing. A separate, independent candidate.
 array<int,256> ids;ids.fill(-1);string syms;bool small_alphabet=true;
 for(char x:src){unsigned v=ubyte(x);if(ids[v]<0){if(syms.size()==16){small_alphabet=false;break;}ids[v]=int(syms.size());syms+=x;}}
 if(small_alphabet&&syms.size()>=2){
  unsigned w=syms.size()<=2?1:syms.size()<=4?2:4;
  string q(1,char(syms.size()));q+=syms;unsigned bits=0,acc=0;
  for(char x:src){acc|=unsigned(ids[ubyte(x)])<<bits;bits+=w;if(bits==8){q+=char(acc);bits=acc=0;}}
  if(bits)q+=char(acc);
  string packed;record(packed,n,ALPHABET,q);
  if(packed.size()<out.size()){out=move(packed);result.counts={};result.counts[ALPHABET]=1;result.used_dict=false;}
 }
 return result;
}
// Build a portable, bounded reference corpus from user-selected files. Exact
// content-defined chunks are deduplicated; the corpus itself is just raw bytes.
void build_raw_dictionary(const fs::path& dest,const vector<string>& sources,size_t limit){
 require_new_output(dest);Stage stage(dest.parent_path());B buffer;buffer.reserve(limit);
 unordered_map<uint64_t,vector<pair<size_t,size_t>>> seen;
 auto add=[&](const B& chunk){
  if(chunk.empty()||chunk.size()>limit-buffer.size())return;
  uint64_t h=14695981039346656037ULL;for(char c:chunk){h^=ubyte(c);h*=1099511628211ULL;}
  auto& list=seen[h];
  for(auto x:list)if(x.second==chunk.size()&&equal(chunk.begin(),chunk.end(),buffer.data()+x.first))return;
  list.emplace_back(buffer.size(),chunk.size());buffer.insert(buffer.end(),chunk.begin(),chunk.end());
 };
 size_t sourceIndex=0;
 cerr<<"Building shared dictionary from "<<sources.size()<<" source file(s) ("+to_string(limit)+" bytes maximum)\n";
 for(const auto& name:sources){
  ++sourceIndex;
  cerr<<"Progress dictionary: file "<<sourceIndex<<"/"<<sources.size()<<", "<<buffer.size()<<" bytes collected\n";
  cerr<<"Reading: "<<name<<"\n";
  ifstream in(fs::u8path(name),ios::binary);if(!in)fail("Cannot open dictionary input: "+name);
  B chunk;chunk.reserve(16384);uint64_t gear=0,scanned=0;char c;
  while(in.get(c)){
   ++scanned;
   chunk.push_back(c);gear=(gear<<1)+mix64(uint64_t(ubyte(c))+0x9e3779b97f4a7c15ULL);
   if(chunk.size()>=16384||(chunk.size()>=512&&(gear&4095)==0)){add(chunk);chunk.clear();gear=0;}
   if((scanned&((8u*1024*1024)-1))==0)cerr<<"Progress dictionary: file "<<sourceIndex<<"/"<<sources.size()<<", scanned "<<scanned<<" bytes, collected "<<buffer.size()<<" bytes\n";
   if(buffer.size()>limit-16384)break;
  }
  if(in.bad())fail("Dictionary corpus read failed");
  add(chunk);if(buffer.size()>limit-16384){cerr<<"Dictionary capacity reached; remaining source data not included.\n";break;}
 }
 if(buffer.empty())fail("Dictionary corpus is empty");
 ofstream o(stage.path,ios::binary);if(!o)fail("Cannot create dictionary");
 write(o,buffer.data(),buffer.size());o.close();if(!o)fail("Dictionary write failed");
 stage.publish(dest);
 cerr<<"Progress dictionary: complete\n";
 cerr<<"Shared dictionary: "<<buffer.size()<<" bytes; SHA-256 "<<hexhash(hashbytes(buffer))<<"\n";
}
vector<uint32_t> external_index(const B& dict,bool fast){
 vector<uint32_t> external;
 if(!dict.empty()){
  size_t slots=HASH_SIZE;
  size_t stride=dict.size()<=4u*1024*1024?1:4;
  if(fast||stride==1)while(slots<(1u<<23)&&slots<2*(dict.size()/stride))slots*=2;
  external.resize(slots);
  for(size_t j=0;j+8<=dict.size();j+=stride)external[anchor_hash(dict.data()+j)&(slots-1)]=uint32_t(j+1);
 }
 return external;
}
bool pack(istream& in,ostream& out,const string& name,uint64_t total,int level,const B& dict,const Options& opt,bool fast=false,const vector<uint32_t>* cached_external=nullptr,int recipe_level=0){
 if(opt.memory<128)fail("Pattern engine needs at least 128 MiB");
 vector<uint32_t> local;
 if(!cached_external)local=external_index(dict,fast);
 const auto& external=cached_external?*cached_external:local;
 write(out,"RNG\30",4);put(out,name.size());write(out,name.data(),name.size());put(out,total);
 out.put(dict.empty()?0:1);
 if(!dict.empty()){auto d=hashbytes(dict);write(out,reinterpret_cast<const char*>(d.data()),d.size());}
 Sha256 hash;array<uint64_t,16> counts{};Progress progress{opt.progress,total};bool used_dict=false;
 for(uint64_t left=total;left;){
  size_t cap=opt.memory<256?4u*1024*1024:opt.memory<512?8u*1024*1024:WINDOW;size_t n=size_t(min<uint64_t>(cap,left));B data(n);read(in,data.data(),n);hash.add(data.data(),n);
  auto r=script(data,level,dict,external,fast);
  B comp;size_t z=0;bool packed=false;
  if(!fast||r.bytes.size()>=128){
   comp.resize(ZSTD_compressBound(r.bytes.size()));
   z=ZSTD_compress(comp.data(),comp.size(),r.bytes.data(),r.bytes.size(),recipe_level?recipe_level:fast?(level>=9?3:1):(level>=12?9:3));
   packed=!ZSTD_isError(z)&&z+vsize(r.bytes.size())<r.bytes.size();
  }
  Window win;win.mode=packed?1:0;win.raw=r.bytes.size();
  if(packed){comp.resize(z);win.bytes=move(comp);}else win.bytes.assign(r.bytes.begin(),r.bytes.end());
  // Avoid expensive searches when the recipe is already exceptionally small.
  if(!fast&&level>=6&&n>=4096&&win.size()>128){
   if(auto f=frame(data);!f.empty())transform_offer(win,f,3,0,0,level,opt);
   if(level>=9&&n>=16384&&win.size()>n/64){
    for(unsigned stride:strides(data)){
     auto t=transform(data,stride,false,false);transform_offer(win,t,2,stride,0,level,opt);
     if(level>=16){t=transform(data,stride,true,false);transform_offer(win,t,2,stride,1,level,opt);}
    }
   }
  }
  if(win.mode<2){used_dict|=r.used_dict;for(size_t j=0;j<counts.size();++j)counts[j]+=r.counts[j];}
  if(win.mode>=2)cerr<<"Pattern window transform "<<((win.mode==2||win.mode==4)?"record stride "+to_string(win.stride):"MP3 frame lanes")<<" accepted: "<<win.bytes.size()<<" bytes\n";
  put(out,n);out.put(char(win.mode));put(out,win.bytes.size());
  if(win.mode)put(out,win.raw);
  if(win.mode==2||win.mode==4){put(out,win.stride);out.put(char(win.delta));}
  write(out,win.bytes.data(),win.bytes.size());
  left-=n;progress.add(n);
 }
 if(in.peek()!=EOF||in.bad())fail("Pattern input changed");
 auto h=hash.finish();write(out,reinterpret_cast<const char*>(h.data()),h.size());
 static const char* labels[]={"literal","fill","ramp","quadratic","tile","xorshift32","LCG32","word counter","SplitMix64","history","shared dictionary","pattern definition","pattern ID","64-bit sequence","xorshift64","bit alphabet"};
 cerr<<"Pattern recipes:";for(size_t j=0;j<counts.size();++j)if(counts[j])cerr<<" "<<labels[j]<<"="<<counts[j];cerr<<"\n";
 if(used_dict)cerr<<"Shared dictionary references used\n";
 return used_dict;
}
#endif
void restore(istream& in,ostream& out,uint64_t total,const Options& opt,bool shared_zstd=false){
 int flags=in.get();if(flags<0||flags>1||(shared_zstd&&flags!=1))fail("Invalid pattern flags");
 if(opt.memory<128)fail("Pattern decoder needs at least 128 MiB");
 B dict;
 if(flags){Sha256::Digest expected{};read(in,reinterpret_cast<char*>(expected.data()),expected.size());
  if(opt.dictionary.empty())fail("This seed needs the original shared dictionary (--dictionary FILE), SHA-256 "+hexhash(expected));
  dict=dictionary(opt.dictionary);if(shared_zstd&&dict.empty())fail("Shared Zstd dictionary is empty");if(hashbytes(dict)!=expected)fail("Shared dictionary SHA-256 mismatch");
 }
 Sha256 hash;Progress progress{opt.progress,total};
 for(uint64_t left=total;left;){
  auto n=get(in);int mode=in.get();auto stored=get(in);
  if(!n||n>WINDOW||n>left||mode<0||mode>(shared_zstd?7:5)||!stored||stored>n+64)fail("Invalid pattern window");
  uint64_t raw=mode?get(in):stored;uint64_t maxraw=(mode==3||mode==5)?n+n/2+64:n+64;
  if(!raw||raw>maxraw||(mode>=6&&raw!=n))fail("Invalid pattern recipe size");
  unsigned stride=0;int delta=0;
  if(mode==2||mode==4){auto v=get(in);delta=in.get();if(v<2||v>4096||v>n||delta<0||delta>1||raw!=n)fail("Invalid pattern stride");stride=unsigned(v);}
  B payload(static_cast<size_t>(stored));read(in,payload.data(),payload.size());
  B decoded;
  if(mode==4||mode==5){
   decoded.resize(size_t(raw));uint64_t limit=128ull*1024*1024;size_t ip=0,op=0;
   auto z=lzma_stream_buffer_decode(&limit,0,nullptr,reinterpret_cast<const uint8_t*>(payload.data()),&ip,payload.size(),reinterpret_cast<uint8_t*>(decoded.data()),&op,decoded.size());
   if(z!=LZMA_OK||ip!=payload.size()||op!=decoded.size())fail("Invalid LZMA pattern transform");
  }else if(mode){
   if(ZSTD_findFrameCompressedSize(payload.data(),payload.size())!=payload.size())fail("Invalid pattern compressed recipe");
   decoded.resize(size_t(raw));auto ctx=ZSTD_createDCtx();if(!ctx)fail("Cannot allocate pattern decoder");
   auto err=ZSTD_DCtx_setParameter(ctx,ZSTD_d_windowLogMax,25);
   auto z=ZSTD_isError(err)?err:mode==6?ZSTD_decompress_usingDict(ctx,decoded.data(),decoded.size(),payload.data(),payload.size(),dict.data(),dict.size()):ZSTD_decompressDCtx(ctx,decoded.data(),decoded.size(),payload.data(),payload.size());
   ZSTD_freeDCtx(ctx);if(ZSTD_isError(z)||z!=raw)fail("Invalid compressed pattern recipe");
  }else decoded=move(payload);
  B b;
  if(mode>=6)b=move(decoded);
  else if(mode==2||mode==4)b=transform(decoded,stride,delta!=0,true);
  else if(mode==3||mode==5)b=unframe(decoded,size_t(n));
  else b=expand(string(decoded.begin(),decoded.end()),size_t(n),dict);
  hash.add(b.data(),b.size());write(out,b.data(),b.size());left-=n;progress.add(b.size());
 }
 Sha256::Digest expected{};read(in,reinterpret_cast<char*>(expected.data()),expected.size());auto actual=hash.finish();
 if(in.peek()!=EOF||in.bad()||actual!=expected)fail("Pattern SHA-256 reconstruction mismatch");
 cerr<<"Pattern SHA-256 verified: "<<hexhash(actual)<<"\n";
}
#include "dictionary.hpp"
} // namespace pat
