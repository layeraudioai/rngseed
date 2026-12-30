#include "version.hpp"
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif
#include <lz4.h>
#include <lz4hc.h>
#define ZSTD_STATIC_LINKING_ONLY
#include <zstd.h>
#include <lzma.h>
#include <iostream>
#include <fstream>
#include <sstream>
#include <vector>
#include <string>
#include <filesystem>
#include <stdexcept>
#include <cstdint>
#include <algorithm>
#include <array>
#include <random>
#include <future>
#include <memory>
#include <deque>
#include <thread>
#include <chrono>
#include <iomanip>
#include <unordered_map>
using namespace std; namespace fs=std::filesystem; using B=vector<char>;
constexpr size_t CHUNK=4*1024*1024;
void fail(const string& s){throw runtime_error(s);}
void put(ostream& o,uint64_t n){while(n>=128){o.put(char((n&127)|128));n>>=7;}o.put(char(n));if(!o)fail("Write failed");}
uint64_t get(istream& i){uint64_t n=0;for(int j=0;j<10;j++){int x=i.get();if(x<0||(j==9&&x>1))fail("Invalid integer");n|=uint64_t(x&127)<<(7*j);if(x<128)return n;}fail("Invalid integer");return 0;}
void read(istream& i,char* p,size_t n){if(n&&!i.read(p,n))fail("Truncated input");}
void write(ostream& o,const char* p,size_t n){if(n&&!o.write(p,n))fail("Write failed");}
uint32_t crc(uint32_t c,const char* p,size_t n){static const auto t=[](){array<uint32_t,256>a{};for(unsigned i=0;i<256;i++){uint32_t v=i;for(int j=0;j<8;j++)v=(v>>1)^(0xedb88320u&(0u-(v&1)));a[i]=v;}return a;}();while(n--)c=(c>>8)^t[(c^static_cast<unsigned char>(*p++))&255];return c;}
void putcrc(ostream& o,uint32_t c){for(int j=0;j<4;j++)o.put(char(c>>(8*j)));if(!o)fail("Write failed");}
uint32_t getcrc(istream& i){uint32_t c=0;for(int j=0;j<4;j++){int x=i.get();if(x<0)fail("Missing checksum");c|=uint32_t(x)<<(8*j);}return c;}
#include "sha256.hpp"
const string alphabet="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
void encode(istream& i,ostream& o,const char* prefix="RN."){o<<prefix;unsigned v=0;int bits=0;char x;while(i.get(x)){v=(v<<8)|static_cast<unsigned char>(x);bits+=8;while(bits>=6){bits-=6;o.put(alphabet[(v>>bits)&63]);}}if(!i.eof())fail("Read failed");if(bits)o.put(alphabet[(v<<(6-bits))&63]);o.put('\n');if(!o)fail("Write failed");}
string decode(const string& s){if(s.substr(0,3)!="R1."&&s.substr(0,3)!="R2."&&s.substr(0,3)!="R3."&&s.substr(0,3)!="R4."&&s.substr(0,3)!="R5."&&s.substr(0,3)!="R6."&&s.substr(0,3)!="R7."&&s.substr(0,3)!="R8."&&s.substr(0,3)!="R9."&&s.substr(0,3)!="RA."&&s.substr(0,3)!="RB."&&s.substr(0,3)!="RC."&&s.substr(0,3)!="RD."&&s.substr(0,3)!="RE."&&s.substr(0,3)!="RF."&&s.substr(0,3)!="RG."&&s.substr(0,3)!="RH."&&s.substr(0,3)!="RI."&&s.substr(0,3)!="RJ."&&s.substr(0,3)!="RK."&&s.substr(0,3)!="RL."&&s.substr(0,3)!="RM."&&s.substr(0,3)!="RN."&&s.substr(0,3)!="RO."&&s.substr(0,3)!="RP.")fail("Invalid seed prefix");string b;unsigned v=0;int bits=0;for(size_t j=3;j<s.size();j++){auto k=alphabet.find(s[j]);if(k==string::npos)fail("Invalid seed character");v=(v<<6)|unsigned(k);bits+=6;if(bits>=8){bits-=8;b+=char(v>>bits);}}if(bits==6||(bits&&(v&((1u<<bits)-1))))fail("Invalid seed padding");return b;}
#include "staging.hpp"
using rngstage::Stage;
using rngstage::require_new_output;
// xorshift32, little-endian words; the seed is the first output state.
uint32_t step(uint32_t x){x^=x<<13;x^=x>>17;x^=x<<5;return x;}
unsigned ubyte(char x){return static_cast<unsigned char>(x);}
uint32_t word(const char* p){uint32_t x=0;for(unsigned j=0;j<4;j++)x|=uint32_t(ubyte(p[j]))<<(8*j);return x;}
template<class F> void procedural(const B& src,int n,B& tmp,const F& consider,int level){
 if(n<2)return;
 if(all_of(src.begin()+1,src.begin()+n,[&](char x){return x==src[0];})){tmp[0]=src[0];consider(1,4);return;}
 unsigned delta=(ubyte(src[1])-ubyte(src[0]))&255;bool match=true;
 for(int j=2;j<n;j++)if(ubyte(src[j])!=((ubyte(src[0])+unsigned(j)*delta)&255)){match=false;break;}
 if(match){tmp[0]=src[0];tmp[1]=char(delta);consider(2,5);}
 if(n>=8){uint32_t x=word(src.data());match=true;for(int j=0;j<n;j++){if(j&&j%4==0)x=step(x);if(ubyte(src[j])!=((x>>(8*(j%4)))&255)){match=false;break;}}if(match){copy_n(src.data(),4,tmp.data());consider(4,7);}}
 // KMP prefix function gives the shortest repeating period, including partial final cycles.
 int cap=min(n-1,level*256);vector<int> pi(n);for(int j=1;j<n;j++){int k=pi[j-1];while(k&&src[j]!=src[k])k=pi[k-1];if(src[j]==src[k])++k;pi[j]=k;}int period=n-pi[n-1];if(period<=cap){copy_n(src.data(),period,tmp.data());consider(period,6);}
}
#include "hybrid.hpp"
struct Options { unsigned threads= max(1u,min(8u,thread::hardware_concurrency())); uint64_t memory=1024; bool progress=false; bool exhaustive=false; bool ultimate=false; unsigned depth=2; string native; string minify="off"; uint64_t rng=0,loss=0; size_t block_size=CHUNK; bool shared=false; bool no_patterns=false; bool fast_patterns=false,print_seed=false; uint64_t short_limit=0; fs::path dictionary; };
uint64_t percent_units(const string& s,uint64_t maxval){
 if(s.empty()||s.find_first_not_of("0123456789.")!=string::npos)fail("Invalid percentage");
 auto dot=s.find('.');string a=s.substr(0,dot),b=dot==string::npos?"":s.substr(dot+1);if(a.empty()||b.size()>4||b.find('.')!=string::npos||a.size()>3)fail("Invalid percentage precision");while(b.size()<4)b+='0';auto v=stoull(a)*10000+stoull(b);if(v>maxval)fail("Percentage out of range");return v;
}
uint64_t budget(uint64_t n,uint64_t units){return (n/1000000)*units+(n%1000000)*units/1000000;}
// Swap equal adjacent 64-byte blocks, strictly inside the first/last 4096 bytes.
void shuffle_block(B& b,uint64_t offset,uint64_t total,uint64_t units){
 if(!units||total<8192)return;
 uint64_t lo=max<uint64_t>(offset,4096),hi=min<uint64_t>(offset+b.size(),total-4096);if(hi<=lo)return;
 uint64_t pairs=budget(hi-lo,units)/128;for(uint64_t j=0;j<pairs;++j){size_t at=size_t(lo-offset+j*128);swap_ranges(b.begin()+at,b.begin()+at+64,b.begin()+at+64);}
}
unsigned workers(const Options& opt,uint64_t per){if(opt.memory<per)fail("Memory budget too low for selected codec/level");return unsigned(min<uint64_t>(opt.threads,opt.memory/per));}
struct Progress {bool enabled; uint64_t total,done=0; chrono::steady_clock::time_point start=chrono::steady_clock::now(),last=start; void add(size_t n){done+=n;auto now=chrono::steady_clock::now();if(!enabled||(done!=total&&now-last<chrono::seconds(1)))return;last=now;double sec=max(0.001,chrono::duration<double>(now-start).count()),rate=done/sec;cerr<<fixed<<setprecision(1)<<"Progress "<<(total?100.0*done/total:100.0)<<"% | "<<rate/1048576<<" MiB/s | ETA "<<(rate?(total-done)/rate:0)<<" s\n";}};
// Reversible byte-plane transform, optionally delta-coded within each plane.
B transform(const B& src,unsigned stride,bool delta,bool inverse){
 B out(src.size());size_t k=0;
 for(unsigned lane=0;lane<stride;++lane){unsigned prev=0;for(size_t j=lane;j<src.size();j+=stride){
  if(inverse){unsigned v=ubyte(src[k++]);if(delta)v=(v+prev)&255;out[j]=char(v);prev=v;}
  else{unsigned v=ubyte(src[j]);out[k++]=char(delta?(v-prev)&255:v);prev=v;}
 }}return out;
}
#include "mp3.hpp"
#include "context.hpp"
struct Block {unsigned kind; B data; size_t original;};
Block compress_block(B src,int level,const string& codec,bool exhaustive=false,int zcap=22,int lcap=9){int effort=level;level=min(level,12);int n=int(src.size());B tmp(max({size_t(LZ4_compressBound(CHUNK)),ZSTD_compressBound(CHUNK),lzma_stream_buffer_bound(CHUNK)})),best(n);
 size_t zbest=n;unsigned kind=0;
 auto consider=[&](size_t z,unsigned k){if(z>0&&z<zbest){copy_n(tmp.data(),z,best.data());zbest=z;kind=k;}};
 if(level&&(codec=="auto"||codec=="procedural"))procedural(src,n,tmp,consider,level);
 if(zbest>1&&level&& (codec=="auto"||codec=="lz4")){
 int z=level<=2?LZ4_compress_fast(src.data(),tmp.data(),n,int(tmp.size()),3-level):LZ4_compress_HC(src.data(),tmp.data(),n,int(tmp.size()),level);if(z>0)consider(z,1);}
 if(zbest>1&&level&&(codec=="auto"||codec=="zstd")){
 size_t z=ZSTD_compress(tmp.data(),tmp.size(),src.data(),n,min(zcap,1+(level-1)*18/11));if(ZSTD_isError(z)){if(codec!="auto")fail(ZSTD_getErrorName(z));cerr<<"Warning: Zstd candidate failed\n";}else consider(z,2);}
 if(zbest>1&&level&&(codec=="auto"||codec=="lzma2")){
 size_t z=0;uint32_t preset=uint32_t(min(lcap,(level-1)*9/11));auto r=lzma_easy_buffer_encode(preset,LZMA_CHECK_NONE,nullptr,reinterpret_cast<const uint8_t*>(src.data()),n,reinterpret_cast<uint8_t*>(tmp.data()),&z,tmp.size());if(r!=LZMA_OK){if(codec!="auto")fail("LZMA2 encode failed");cerr<<"Warning: LZMA2 candidate failed\n";}else consider(z,3);}
 if(level&&zbest>12&&(codec=="auto"||codec=="procedural"||codec=="hybrid")){auto h=hybrid(src,n,level); if(level>=6){auto alt=hybrid(src,n,level,true);if(alt.size()<h.size())h=move(alt);}if(h.size()<zbest){copy(h.begin(),h.end(),tmp.begin());consider(h.size(),8);}}
 // Extra lossless candidates; retain the smallest representation only.
 if(effort>=13 && zbest>1 && (codec=="auto"||codec=="zstd")){
  for(int l=20;l<=min(zcap,20+(effort-13)/2);++l){auto z=ZSTD_compress(tmp.data(),tmp.size(),src.data(),n,l);if(!ZSTD_isError(z))consider(z,2);}
 }
 if(effort>=16 && zbest>1 && lcap==9 && (codec=="auto"||codec=="lzma2")){
  size_t z=0;auto r=lzma_easy_buffer_encode(9|LZMA_PRESET_EXTREME,LZMA_CHECK_NONE,nullptr,reinterpret_cast<const uint8_t*>(src.data()),n,reinterpret_cast<uint8_t*>(tmp.data()),&z,tmp.size());if(r==LZMA_OK)consider(z,3);
 }
 if(effort>=13&&zbest>16&&codec=="auto"){
  for(unsigned stride:{1u,2u,3u,4u,8u,16u})for(bool delta:{false,true}){
   if(stride==1&&!delta)continue;
   if(effort<16&&stride>4)continue;
   auto t=transform(src,stride,delta,false);
   auto z=ZSTD_compress(tmp.data()+2,tmp.size()-2,t.data(),t.size(),min(zcap,effort>=19?19:9));
   if(!ZSTD_isError(z)){tmp[0]=char(stride);tmp[1]=char(delta);consider(z+2,11);}
  }
 }
 if(effort>=13&&zbest>16&&codec=="auto"){
  auto t=mp3shuffle(src);if(!t.empty()){
   for(int l:{9,19}){auto z=ZSTD_compress(tmp.data(),tmp.size(),t.data(),t.size(),min(zcap,l));if(!ZSTD_isError(z))consider(z,12);}
  }
 }
 if(effort>=16&&zbest>16&&(codec=="context"||(codec=="auto"&&(exhaustive||zbest>size_t(n)*3/4)))){auto t=context_encode(src);if(t.size()<zbest){copy(t.begin(),t.end(),tmp.begin());consider(t.size(),14);}}
 if(kind){best.resize(zbest);return {kind,move(best),size_t(n)};}return {0,move(src),size_t(n)};
}
// Partial matches against the immediately preceding block. Exact verification is mandatory.
uint64_t anchor(const char* p){return word64(p);}
B partial(const B& src,const B& prev){
 if(prev.size()<64||src.size()<64)return {};
 unordered_map<uint64_t,size_t> index;index.reserve(prev.size()/64);
 for(size_t j=0;j+64<=prev.size();j+=64)index.emplace(anchor(prev.data()+j),j);
 ostringstream out(ios::binary);size_t pos=0,literal=0;
 auto flush=[&](size_t end){if(end>literal){put(out,(end-literal)*2);write(out,src.data()+literal,end-literal);}};
 while(pos+64<=src.size()){
  auto it=index.find(anchor(src.data()+pos));size_t len=0,off=0;
  if(it!=index.end()){off=it->second;while(pos+len<src.size()&&off+len<prev.size()&&src[pos+len]==prev[off+len])++len;}
  if(len>=64){flush(pos);put(out,len*2+1);put(out,off);pos+=len;literal=pos;}else ++pos;
 }
 flush(src.size());auto str=out.str();return B(str.begin(),str.end());
}
B unpartial(const B& payload,const B& prev,size_t n){
 istringstream in(string(payload.begin(),payload.end()),ios::binary);B out(n);size_t pos=0;
 while(pos<n){auto tag=get(in),len=tag/2;if(!len||len>n-pos)fail("Invalid partial length");if(tag&1){auto off=get(in);if(off>prev.size()||len>prev.size()-off)fail("Invalid partial reference");copy_n(prev.data()+off,size_t(len),out.data()+pos);}else read(in,out.data()+pos,size_t(len));pos+=size_t(len);}
 if(in.peek()!=EOF)fail("Extra partial records");
 return out;
}
// Wrap a recipe in a bounded second compression stage, including its metadata.
Block wrap_recipe(Block b,int level,const string& codec,int zcap=22){
 if(level<16||codec!="auto"||b.kind==0||b.data.size()<16)return b;
 B tmp(ZSTD_compressBound(b.data.size()));
 B best;
 for(int l:{3,9,19}){
  auto z=ZSTD_compress(tmp.data(),tmp.size(),b.data.data(),b.data.size(),min(zcap,l));
  if(ZSTD_isError(z))continue;
  if(z+1<b.data.size()){
   B payload{char(b.kind)};payload.insert(payload.end(),tmp.begin(),tmp.begin()+z);
   if(best.empty()||payload.size()<best.size())best=move(payload);
  }
 }
 if(!best.empty())return {15,move(best),b.original};
 return b;
}
void pack(istream& i,ostream& o,const string& name,uint64_t total,int level,const string& codec,const Options& opt){
 write(o,opt.shared?"RNG\26":"RNG\16",4);put(o,name.size());write(o,name.data(),name.size());put(o,total);
 uint64_t per=64;int zcap=22,lcap=9;unsigned count=1;
 if(codec=="auto"&&!opt.exhaustive){
  // Reserve history and coordinator buffers; budget remaining memory across workers.
  if(opt.memory<128)fail("AUTO needs at least 128 MiB total memory");
  count=unsigned(min<uint64_t>({opt.threads,(opt.memory-64)/64,max<uint64_t>(1,(total/opt.block_size+(total%opt.block_size!=0)))}));
  per=(opt.memory-64)/count;
  uint64_t available=(per-48)*1048576;
  while(zcap>1&&ZSTD_estimateCCtxSize_usingCParams(ZSTD_getCParams(zcap,CHUNK,131072))>available)--zcap;
  while(lcap>0&&lzma_easy_encoder_memusage(lcap)>available)--lcap;
  cerr<<"AUTO memory-aware caps: Zstd "<<zcap<<", LZMA preset "<<lcap<<" (use --exhaustive for full search)\n";
 }else{
  if(level&&(codec=="auto"||codec=="lzma2")){auto mem=lzma_easy_encoder_memusage(uint32_t((min(level,12)-1)*9/11));per=max(per,64+(mem+1048575)/1048576);}
  if(level&&(codec=="auto"||codec=="zstd"))per=max<uint64_t>(per,level>=13?768:128);
  count=workers(opt,per+32);
 }
 cerr<<"Encoding workers: "<<count<<" / "<<opt.threads<<" requested (estimated budget "<<per<<" MiB/worker)\n";
 deque<future<Block>> q; deque<pair<uint64_t,B>> history; uint64_t index=0;size_t history_bytes=0;uint32_t c=~0u;Progress progress{opt.progress,total};
 auto drain=[&]{auto b=wrap_recipe(q.front().get(),level,codec,zcap);q.pop_front();put(o,b.original);put(o,uint64_t(b.data.size())*16+b.kind);write(o,b.data.data(),b.data.size());if(opt.progress)cerr<<"Block codec "<<b.kind<<": "<<b.original<<" -> "<<b.data.size()<<" bytes\n";progress.add(b.original);};
 while(total){size_t n=min<uint64_t>(opt.block_size,total);B src(n);read(i,src.data(),n);if(opt.exhaustive&&level>=13&&codec=="auto"&&n==CHUNK){uint64_t hash=0;for(size_t j=0;j<n;++j){hash=(hash<<1)+uint64_t(ubyte(src[j]))*0x9e3779b97f4a7c15ULL;if(j>=1024*1024&&(hash&0x1fffff)==0){size_t cut=j+1;i.seekg(-static_cast<streamoff>(n-cut),ios::cur);if(!i)fail("Cannot seek input");n=cut;src.resize(n);break;}}}c=crc(c,src.data(),n);uint64_t distance=0; if(level&&codec=="auto"){for(auto it=history.rbegin();it!=history.rend();++it){if(it->second==src){distance=index-it->first;break;}}} B dict;if(!distance&&level>=13&&codec=="auto"&&!history.empty()){const auto& prev=history.back().second;dict.assign(prev.end()-min<size_t>(prev.size(),131072),prev.end());} B patch;if(!distance&&level>=6&&codec=="auto"&&!history.empty())patch=partial(src,history.back().second); if(level&&codec=="auto"){history.emplace_back(index,src);history_bytes+=src.size();while(history.size()>(opt.shared?255u:8u)||history_bytes>32u*1024*1024){history_bytes-=history.front().second.size();history.pop_front();}} ++index; if(distance){q.push_back(async(launch::deferred,[distance,n]{return Block{9,B{char(distance)},n};}));}else{q.push_back(async(count==1?launch::deferred:launch::async,[src=move(src),patch=move(patch),dict=move(dict),level,codec,exhaustive=opt.exhaustive,zcap,lcap]() mutable {B candidate;if(!dict.empty()){auto ctx=ZSTD_createCCtx();if(!ctx)fail("Cannot allocate dictionary encoder");candidate.resize(ZSTD_compressBound(src.size()));auto z=ZSTD_compress_usingDict(ctx,candidate.data(),candidate.size(),src.data(),src.size(),dict.data(),dict.size(),min(zcap,level>=19?19:9));ZSTD_freeCCtx(ctx);if(ZSTD_isError(z)||z>=src.size())candidate.clear();else candidate.resize(z);}auto b=compress_block(move(src),level,codec,exhaustive,zcap,lcap);if(!candidate.empty()&&candidate.size()<b.data.size())b=Block{13,move(candidate),b.original};if(!patch.empty()&&patch.size()<b.data.size())return Block{10,move(patch),b.original};return b;}));}total-=n;if(q.size()>=count)drain();}while(!q.empty())drain();if(i.peek()!=EOF||i.bad())fail("Input changed or read failed");putcrc(o,~c);
}
struct Header{string name;uint64_t total;int version;uint32_t expected;};
Header header(istream& i){char m[4];read(i,m,4);if(string(m,3)!="RNG"||(m[3]!=1&&m[3]!=2&&m[3]!=3&&m[3]!=4&&m[3]!=5&&m[3]!=6&&m[3]!=7&&m[3]!=8&&m[3]!=9&&m[3]!=10&&m[3]!=11&&m[3]!=12&&m[3]!=13&&m[3]!=14&&m[3]!=15&&m[3]!=16&&m[3]!=17&&m[3]!=18&&m[3]!=19&&m[3]!=20&&m[3]!=21&&m[3]!=22&&m[3]!=23&&m[3]!=24&&m[3]!=25))fail("Unknown seed format");auto k=get(i);if(!k||k>4096)fail("Invalid filename");string name(size_t(k),'\0');read(i,name.data(),name.size());if(name=="."||name==".."||name.find_first_of("/\\:")!=string::npos||name.find('\0')!=string::npos)fail("Unsafe filename");auto n=get(i);return {name,n,m[3],m[3]==1?getcrc(i):0};}
B decompress_block(B src,unsigned kind,int n){size_t z=src.size();B dst(n);const char* p=src.data();
 if(kind==1){if(LZ4_decompress_safe(src.data(),dst.data(),int(z),n)!=n)fail("Invalid LZ4 block");p=dst.data();}
 else if(kind==2){auto frame=ZSTD_findFrameCompressedSize(src.data(),z);if(ZSTD_isError(frame)||frame!=z)fail("Invalid Zstd frame");auto ctx=ZSTD_createDCtx();if(!ctx)fail("Cannot allocate Zstd decoder");auto r=ZSTD_DCtx_setParameter(ctx,ZSTD_d_windowLogMax,24);if(!ZSTD_isError(r))r=ZSTD_decompressDCtx(ctx,dst.data(),n,src.data(),z);ZSTD_freeDCtx(ctx);if(ZSTD_isError(r)||r!=size_t(n))fail("Invalid Zstd block");p=dst.data();}
 else if(kind==3){uint64_t limit=128ull*1024*1024;size_t inpos=0,outpos=0;auto r=lzma_stream_buffer_decode(&limit,0,nullptr,reinterpret_cast<const uint8_t*>(src.data()),&inpos,z,reinterpret_cast<uint8_t*>(dst.data()),&outpos,n);if(r!=LZMA_OK||inpos!=z||outpos!=size_t(n))fail("Invalid LZMA2 block");p=dst.data();}
 else if(kind==8){unhybrid(src,z,dst,n);p=dst.data();}
 else if(kind==12){auto len=ZSTD_getFrameContentSize(src.data(),z);if(len==ZSTD_CONTENTSIZE_ERROR||len==ZSTD_CONTENTSIZE_UNKNOWN||len>uint64_t(n)*2+16||len<uint64_t(n))fail("Invalid MP3 transform size");return mp3unshuffle(decompress_block(move(src),2,int(len)),n);}
 else if(kind==11){if(z<3||ubyte(src[0])<1||ubyte(src[0])>16||ubyte(src[1])>1)fail("Invalid transform");unsigned stride=ubyte(src[0]);bool delta=src[1]!=0;B payload(src.begin()+2,src.end());return transform(decompress_block(move(payload),2,n),stride,delta,true);}
 else if(kind==14)return context_decode(src,n);
 else if(kind>8)fail("Unknown codec");
 else if(kind>=4){
 if((kind==4&&z!=1)||(kind==5&&z!=2)||(kind==6&&z>=uint64_t(n))||(kind==7&&z!=4))fail("Invalid procedural block");
 uint32_t x=kind==7?word(src.data()):0;
 for(int j=0;j<n;j++){if(kind==4)dst[j]=src[0];else if(kind==5)dst[j]=char((ubyte(src[0])+unsigned(j)*ubyte(src[1]))&255);else if(kind==6)dst[j]=src[j%z];else{if(j&&j%4==0)x=step(x);dst[j]=char(x>>(8*(j%4)));}}p=dst.data();}
 else if(z!=uint64_t(n)) {
     fail("Invalid raw block");
 }
 return p==src.data()?move(src):move(dst);}
void unpack(istream& i,ostream& o,Header h,const Options& opt){uint32_t c=~0u;auto left=h.total;unsigned count=workers(opt,h.version>=7?192:160);cerr<<"Decoding workers: "<<count<<"\n";deque<future<B>> q;deque<B> history;size_t history_bytes=0;Progress progress{opt.progress,h.total};auto drain=[&]{auto b=q.front().get();q.pop_front();c=crc(c,b.data(),b.size());write(o,b.data(),b.size());progress.add(b.size());if(h.version>=7){history_bytes+=b.size();history.push_back(move(b));while(history.size()>(h.version==22?255u:8u)||history_bytes>32u*1024*1024){history_bytes-=history.front().size();history.pop_front();}}};
 while(left){auto base=h.version>=5?16:h.version==4?8:h.version==3?4:2;auto length=h.version>=11?get(i):min<uint64_t>(CHUNK,left);if(!length||length>CHUNK||length>left)fail("Invalid block length");auto tag=get(i),z=tag/base;unsigned kind=unsigned(tag%base);int n=int(length);if(!z||z>CHUNK)fail("Invalid block");if((kind==14&&h.version<12)||(kind==12&&h.version<10)||(kind==11&&h.version<9))fail("Invalid transform version");B src(z);read(i,src.data(),size_t(z));if(kind==15){if(h.version<14||z<2)fail("Invalid wrapped recipe");kind=ubyte(src[0]);if(kind==0||kind==15)fail("Invalid inner codec");B payload(src.begin()+1,src.end());auto len=ZSTD_getFrameContentSize(payload.data(),payload.size());if(len==ZSTD_CONTENTSIZE_ERROR||len==ZSTD_CONTENTSIZE_UNKNOWN||len>CHUNK||len<=z)fail("Invalid recipe length");src=decompress_block(move(payload),2,int(len));z=src.size();}if(kind==13&&h.version>=11){while(!q.empty())drain();if(history.empty())fail("Missing dictionary history");const auto& prev=history.back();size_t ds=min<size_t>(prev.size(),131072);B b(n);auto ctx=ZSTD_createDCtx();if(!ctx)fail("Cannot allocate dictionary decoder");auto frame=ZSTD_findFrameCompressedSize(src.data(),z);auto r=ZSTD_DCtx_setParameter(ctx,ZSTD_d_windowLogMax,24);if(!ZSTD_isError(r)&&frame==z)r=ZSTD_decompress_usingDict(ctx,b.data(),b.size(),src.data(),z,prev.data()+prev.size()-ds,ds);else r=0;ZSTD_freeDCtx(ctx);if(ZSTD_isError(r)||r!=size_t(n))fail("Invalid dictionary block");q.push_back(async(launch::deferred,[b=move(b)]() mutable{return move(b);}));}else if(kind==10&&h.version>=8){while(!q.empty())drain();if(history.empty())fail("Missing partial history");auto b=unpartial(src,history.back(),n);q.push_back(async(launch::deferred,[b=move(b)]() mutable{return move(b);}));}else if(kind==9&&h.version>=7){while(!q.empty())drain();if(z!=1||ubyte(src[0])==0||ubyte(src[0])>history.size())fail("Invalid block reference");B copy=history[history.size()-ubyte(src[0])];if(copy.size()!=size_t(n))fail("Invalid reference length");q.push_back(async(launch::deferred,[b=move(copy)]() mutable{return move(b);}));}else{q.push_back(async(count==1?launch::deferred:launch::async,decompress_block,move(src),kind,n));}left-=n;if(q.size()>=count)drain();}while(!q.empty())drain();if(h.version>=2)h.expected=getcrc(i);if(i.peek()!=EOF||i.bad()||~c!=h.expected)fail("Seed integrity check failed");}
#include "native.hpp"
#include "patterns.hpp"
// Version 15 envelope: a v14 seed compressed into a second v14 seed.
void restore(istream& i,ostream& o,Header h,const Options& opt,unsigned depth=0){
 if(depth>=8)fail("Chain depth limit exceeded");
 if(h.version==24||h.version==25){pat::restore(i,o,h.total,opt,h.version==25);return;}
 if(h.version==23){auto original_size=get(i);Sha256::Digest original{},expected{};read(i,reinterpret_cast<char*>(original.data()),32);read(i,reinterpret_cast<char*>(expected.data()),32);auto metadata_crc=getcrc(i);uint32_t mc=crc(~0u,reinterpret_cast<const char*>(original.data()),32);mc=crc(mc,reinterpret_cast<const char*>(expected.data()),32);if(~mc!=metadata_crc)fail("SHA metadata CRC mismatch");auto inner=header(i);if(inner.version==23||inner.total!=h.total||inner.name!=h.name||original_size<h.total)fail("Invalid SHA envelope");HashBuffer buf(&o);ostream checked(&buf);restore(i,checked,inner,opt,depth);if(!checked||buf.count!=h.total||buf.hash.finish()!=expected)fail("SHA-256 reconstruction mismatch");cerr<<"Original SHA-256: "<<hexhash(original)<<"\nReconstructed SHA-256: "<<hexhash(expected)<<"\nSHA-256 verified\n";return;}
 if(h.version<15||h.version==22){unpack(i,o,h,opt);return;}
 if(h.version==21){auto removed=get(i);if(!removed||removed>UINT64_MAX-h.total||removed>budget(h.total+removed,100000))fail("Invalid metadata removal count");auto inner=header(i);if(inner.total!=h.total||inner.name!=h.name||(inner.version>=20&&inner.version!=22))fail("Invalid metadata seed");restore(i,o,inner,opt,depth);cerr<<"Metadata removed: "<<removed<<" bytes\n";return;}
 if(h.version==20){auto units=get(i),changed=get(i);auto expected=getcrc(i);if(units>1000||changed>budget(h.total,100000))fail("Invalid preprocessing metadata");auto inner=header(i);if(inner.total!=h.total||inner.name!=h.name||(inner.version>=20&&inner.version!=22))fail("Invalid preprocessing stage");Stage tmp(fs::temp_directory_path());ofstream t(tmp.path,ios::binary);restore(i,t,inner,opt,depth);t.close();if(!t)fail("Preprocessing stage write failed");ifstream f(tmp.path,ios::binary);uint32_t c=~0u;for(uint64_t off=0;off<h.total;){B b(min<uint64_t>(CHUNK,h.total-off));read(f,b.data(),b.size());shuffle_block(b,off,h.total,units);c=crc(c,b.data(),b.size());write(o,b.data(),b.size());off+=b.size();}if(~c!=expected||f.peek()!=EOF)fail("Preprocessing CRC mismatch");if(changed)cerr<<"Lossy seed: "<<changed<<" changed bytes\n";return;}

 auto inner=header(i);if(inner.version!=14)fail("Invalid chain stage");
 Stage temp(fs::temp_directory_path());
 ofstream intermediate(temp.path,ios::binary);unpack(i,intermediate,inner,opt);intermediate.close();if(!intermediate)fail("Intermediate write failed");
 ifstream f(temp.path,ios::binary);if(h.version==16){native_restore(f,o,h.total);return;}if(h.version==19){auto original=header(f);if(original.total!=h.total||original.name!=h.name)fail("Invalid recursive metadata");restore(f,o,original,opt,depth+1);return;}if(h.version>=17){stream_restore(f,o,h.total,h.version==17);return;}auto original=header(f);
 if(original.version!=14||original.total!=h.total||original.name!=h.name)fail("Invalid chain metadata");
 unpack(f,o,original,opt);
}
#ifdef ENCODER
void ultimate_pack(const fs::path& input,Stage& output,uint64_t total,int level,const Options& opt,const string& override_name=""){
 auto name=override_name.empty()?input.filename().u8string():override_name;
 auto make=[&](const fs::path& from,const fs::path& to,const string& c,const string& n,const Options& options){ifstream i(from,ios::binary);ofstream o(to,ios::binary);if(!i||!o)fail("Cannot open chain stage");pack(i,o,n,fs::file_size(from),level,c,options);o.close();if(!o)fail("Chain write failed");};
 if(opt.native.empty())make(input,output.path,"auto",name,opt);
 if(opt.native.empty())cerr<<"Direct AUTO: "<<fs::file_size(output.path)<<" bytes\n";
 // Avoid redundant second-stage work on tiny inputs or already compact recipes.
 // Exhaustive mode retains the full legacy search.
 bool compact=opt.native.empty()&&!opt.exhaustive&&fs::file_size(output.path)<=128;
 if(compact){cerr<<"Adaptive search: compact recipe; skipping optional candidates\n";return;}

 for(const string c:{"lz4","zstd","lzma2","native-lz4","native-zstd","native-xz"}){if(!opt.native.empty()&&c!=opt.native)continue;try{
  Stage attempt(output.parent());auto first=attempt.dir/"first",second=attempt.dir/"second",candidate=attempt.path;
  if(c=="native-lz4")native_pack(input,first,level);else if(c=="native-zstd"||c=="native-xz")stream_pack(input,first,level,c=="native-zstd",opt.memory);else make(input,first,c,name,opt);make(first,second,"auto","stage.rngseed",opt);
  ofstream o(candidate,ios::binary);write(o,c=="native-lz4"?"RNG\20":c=="native-zstd"?"RNG\21":c=="native-xz"?"RNG\22":"RNG\17",4);put(o,name.size());write(o,name.data(),name.size());put(o,total);
  ifstream i(second,ios::binary);o<<i.rdbuf();o.close();if(!o||i.bad())fail("Chain copy failed");i.close();
  {error_code ec;fs::remove(first,ec);fs::remove(second,ec);}
  auto size=fs::file_size(candidate);cerr<<"Chain "<<c<<": "<<size<<" bytes\n";
  if(!opt.native.empty()||size<fs::file_size(output.path)){output.select(attempt);cerr<<"Chain accepted\n";}
 }catch(const exception& e){if(!opt.native.empty())throw;cerr<<"Chain failed: "<<e.what()<<"\n";}}
 // Search smaller independent seed blocks, retaining the complete winner.
 if(opt.native.empty()&&level>0&&total>65536){for(size_t block:{size_t(65536),size_t(262144),size_t(16384),size_t(1048576)}){try{Stage attempt(output.parent());if(!opt.exhaustive&&block>=total){cerr<<"Adaptive search: redundant block size "<<block<<" skipped\n";continue;}Options sub=opt;sub.block_size=block;sub.shared=true;make(input,attempt.path,"auto",name,sub);auto size=fs::file_size(attempt.path);cerr<<"Shared-history seed search "<<block<<": "<<size<<" bytes\n";if(size<fs::file_size(output.path))output.select(attempt);}catch(const exception& e){cerr<<"Sub-block search failed: "<<e.what()<<"\n";}}}
 // Recompress the complete winning seed; retain only strict size improvements.
 for(unsigned d=2;d<opt.depth;++d){try{
  Stage attempt(output.parent());auto second=attempt.dir/"recursive-inner",candidate=attempt.path;
  make(output.path,second,"auto","stage.rngseed",opt);
  ofstream o(candidate,ios::binary);write(o,"RNG\23",4);put(o,name.size());write(o,name.data(),name.size());put(o,total);
  ifstream i(second,ios::binary);o<<i.rdbuf();o.close();if(!o||i.bad())fail("Recursive copy failed");i.close();
  {error_code ec;fs::remove(second,ec);}
  auto size=fs::file_size(candidate);cerr<<"Recursive stage "<<d+1<<": "<<size<<" bytes\n";
  if(size>=fs::file_size(output.path)){cerr<<"Recursive search stopped: no improvement\n";break;}
  output.select(attempt);
 }catch(const exception& e){cerr<<"Recursive stage failed: "<<e.what()<<"\n";break;}}
}
#include "metadata.hpp"
void metadata_candidate(const fs::path& input,Stage& output,uint64_t total,int level,const string& codec,const Options& opt){
 if(opt.minify!="metadata"||!opt.loss)return;
 Stage work(output.parent());Stage inner(output.parent());Stage wrapper(output.parent());auto transformed=work.dir/"clean",candidate=wrapper.path;auto name=input.filename().u8string();
 ifstream in(input,ios::binary);ofstream out(transformed,ios::binary);if(!in||!out)fail("Cannot open metadata working copy");auto removed=strip_png(in,out,total,budget(total,opt.loss));out.close();if(!out)fail("Metadata copy failed");if(!removed){cerr<<"No supported metadata removal within budget\n";return;}
 if(opt.ultimate)ultimate_pack(transformed,inner,total-removed,level,opt,name);else{ifstream f(transformed,ios::binary);ofstream o(inner.path,ios::binary);pack(f,o,name,total-removed,level,codec,opt);o.close();if(!o)fail("Metadata seed write failed");}
 ofstream o(candidate,ios::binary);write(o,"RNG\25",4);put(o,name.size());write(o,name.data(),name.size());put(o,total-removed);put(o,removed);ifstream f(inner.path,ios::binary);o<<f.rdbuf();o.close();if(!o||f.bad())fail("Metadata wrapper failed");f.close();
 cerr<<"PNG metadata candidate: "<<fs::file_size(candidate)<<" bytes; removed: "<<removed<<" bytes\n";if(fs::file_size(candidate)<fs::file_size(output.path)){output.select(wrapper);cerr<<"Metadata candidate accepted\n";}
}
void preprocess_candidate(const fs::path& input,Stage& output,uint64_t total,int level,const string& codec,const Options& opt){
 if(!opt.rng&&!opt.loss)return;
 Stage work(output.parent());Stage inner(output.parent());Stage wrapper(output.parent());auto name=input.filename().u8string();auto transformed=work.dir/"transformed",candidate=wrapper.path;
 ifstream in(input,ios::binary);ofstream out(transformed,ios::binary);if(!in||!out)fail("Cannot open preprocessing copy");uint64_t changed=0,limit=budget(total,opt.loss);uint32_t c=~0u;
 for(uint64_t off=0;off<total;){B b(min<uint64_t>(CHUNK,total-off));read(in,b.data(),b.size());
 // Opt-in byte quantization: only interior bytes; preserve length. No format safety guarantee.
 for(size_t j=0;j<b.size()&&changed<limit;++j){uint64_t at=off+j;if(at<4096||total-at<=4096)continue;char q=char(ubyte(b[j])&0xf0);if(q!=b[j]){b[j]=q;++changed;}}
 c=crc(c,b.data(),b.size());shuffle_block(b,off,total,opt.rng);write(out,b.data(),b.size());off+=b.size();}
 out.close();if(!out||in.peek()!=EOF||in.bad())fail("Preprocessing copy failed");
 if(opt.ultimate)ultimate_pack(transformed,inner,total,level,opt,name);else{ifstream f(transformed,ios::binary);ofstream o(inner.path,ios::binary);pack(f,o,name,total,level,codec,opt);o.close();if(!o)fail("Preprocessing seed write failed");}
 ofstream o(candidate,ios::binary);write(o,"RNG\24",4);put(o,name.size());write(o,name.data(),name.size());put(o,total);put(o,opt.rng);put(o,changed);putcrc(o,~c);ifstream f(inner.path,ios::binary);o<<f.rdbuf();o.close();if(!o||f.bad())fail("Preprocessing wrapper failed");f.close();
 cerr<<"Preprocessing candidate: "<<fs::file_size(candidate)<<" bytes; changed bytes: "<<changed<<" / "<<limit<<"\n";
 if(fs::file_size(candidate)<fs::file_size(output.path)){output.select(wrapper);cerr<<"Preprocessing accepted\n";}else cerr<<"Preprocessing rejected: no size improvement\n";
}

#endif
#ifdef ENCODER
#include "aio.hpp"
#endif
int run(vector<string> a){auto started=chrono::steady_clock::now();try{
if(a.size()>1&&a[1]=="--inspect-dictionary"){
 if(a.size()!=3&&(a.size()!=4||a[3]!="--all-patterns"))fail("Usage: --inspect-dictionary DICTIONARY [--all-patterns]");
 pat::inspect_dictionary(fs::u8path(a[2]),a.size()==4);return 0;
}
#ifdef ENCODER
if(a.size()>1&&a[1]=="--aio"){aio::run_aio(a);return 0;}
if(a.size()>1&&a[1]=="--make-dictionary"){
 if(a.size()<4)fail("Usage: rngenc --make-dictionary DICTIONARY [--dict-limit-kib N] [--dict-raw] FILE [FILE ...]");
 bool raw=false,limit_set=false;size_t kib=1024;vector<string> files;
 for(size_t j=3;j<a.size();++j){
  if(a[j]=="--dict-raw"){if(raw)fail("Duplicate --dict-raw");raw=true;}
  else if(a[j]=="--dict-limit-kib"){if(limit_set||j+1>=a.size())fail("Missing or duplicate dictionary limit");size_t k=0;auto n=stoull(a[++j],&k);if(k!=a[j].size()||n<16||n>32768)fail("Dictionary limit must be 16..32768 KiB");kib=size_t(n);limit_set=true;}
  else if(a[j]=="--"){files.insert(files.end(),a.begin()+j+1,a.end());break;}
  else files.push_back(a[j]);
 }
 if(files.empty())fail("No dictionary source files");
 if(raw)pat::build_raw_dictionary(fs::u8path(a[2]),files,(limit_set?kib:32768)*1024);
 else pat::build_smart_dictionary(fs::u8path(a[2]),files,kib*1024);
 return 0;
}
#endif
Options opt; bool ht=false,hm=false,hd=false; for(size_t j=1;j<a.size();){
if(a[j]=="--dictionary"){if(!opt.dictionary.empty()||j+1>=a.size())fail("Missing or duplicate dictionary");opt.dictionary=fs::u8path(a[j+1]);if(opt.dictionary.empty())fail("Empty dictionary path");a.erase(a.begin()+j,a.begin()+j+2);continue;}
if(a[j]=="--fast-patterns"){opt.fast_patterns=true;a.erase(a.begin()+j);continue;}
if(a[j]=="--print-seed"){opt.print_seed=true;a.erase(a.begin()+j);continue;}
if(a[j]=="--no-patterns"){opt.no_patterns=true;a.erase(a.begin()+j);continue;}
if(a[j]=="--short"){if(opt.short_limit||j+1>=a.size())fail("Usage: --short MAX_CHARACTERS");size_t k;auto n=stoull(a[j+1],&k);if(k!=a[j+1].size()||n<16||n>30000)fail("Short seed limit must be 16..30000");opt.short_limit=n;a.erase(a.begin()+j,a.begin()+j+2);continue;}
if(a[j]=="--minify"||a[j]=="--rng"||a[j]=="--lossy"){if(j+1>=a.size())fail("Missing preprocessing value");if(a[j]=="--minify"){opt.minify=a[j+1];if(opt.minify!="off"&&opt.minify!="reversible"&&opt.minify!="metadata")fail("Minify must be off, reversible or metadata");}else if(a[j]=="--rng")opt.rng=percent_units(a[j+1],1000);else opt.loss=percent_units(a[j+1],100000);a.erase(a.begin()+j,a.begin()+j+2);continue;}if(a[j]=="--native-lz4"||a[j]=="--native-zstd"||a[j]=="--native-xz"){if(!opt.native.empty())fail("Duplicate native chain");opt.native=a[j].substr(2);opt.ultimate=true;a.erase(a.begin()+j);continue;}if(a[j]=="--depth"){if(hd||j+1>=a.size())fail("Missing or duplicate depth");size_t k;auto v=stoul(a[j+1],&k);if(k!=a[j+1].size()||v<2||v>8)fail("Depth must be 2..8");opt.depth=unsigned(v);hd=true;a.erase(a.begin()+j,a.begin()+j+2);continue;}if(a[j]=="--ultimate"){opt.ultimate=true;a.erase(a.begin()+j);continue;}if(a[j]=="--exhaustive"){opt.exhaustive=true;a.erase(a.begin()+j);continue;}if(a[j]=="--progress"){opt.progress=true;a.erase(a.begin()+j);continue;}if(a[j]=="--threads"||a[j]=="--memory"){bool t=a[j]=="--threads";if(j+1>=a.size()||(t?ht:hm))fail("Missing or duplicate resource option");size_t k;auto v=stoull(a[j+1],&k);if(k!=a[j+1].size()||!v||v>(t?256:1048576))fail("Invalid resource option");if(t){opt.threads=unsigned(v);ht=true;}else{opt.memory=v;hm=true;}a.erase(a.begin()+j,a.begin()+j+2);continue;}++j;}size_t argc=a.size();if(argc==2&&(a[1]=="--version")){cout<<"RNGSeed " RNGSEED_VERSION "\n";return 0;}if(opt.progress)cerr<<"RNGSeed " RNGSEED_VERSION " (pattern engine; unique-stage publication)\n";
#ifdef ENCODER
if (argc<3) {
    fail("Usage: rngenc FILE LEVEL [--file SEEDFILE] [--codec auto|lz4|zstd|lzma2|raw|procedural|hybrid|context|patterns|patterns-fast] [--dictionary FILE] [--short N] [--print-seed] [--fast-patterns] [--no-patterns]");
}
size_t pos;
int level=stoi(a[2],&pos);
if(pos!=a[2].size()||level<0||level>20)fail("Level must be 0..20");
string codec="auto";
fs::path dest;
bool hasfile=false,hascodec=false;
for(size_t j=3;j<argc;j+=2){
 if(j+1>=argc)fail("Missing option value");
 if(a[j]=="--file"&&!hasfile){dest=fs::u8path(a[j+1]);hasfile=true;}
 else if(a[j]=="--codec"&&!hascodec){codec=a[j+1];hascodec=true;}
 else fail("Unknown or duplicate option");
}
if(codec!="auto"&&codec!="lz4"&&codec!="zstd"&&codec!="lzma2"&&codec!="raw"&&
   codec!="procedural"&&codec!="hybrid"&&codec!="context"&&codec!="patterns"&&codec!="patterns-fast")fail("Unknown codec");
bool fast_only=codec=="patterns-fast";
bool force_patterns=codec=="patterns"||fast_only;
bool manual_patterns=!force_patterns&&codec!="auto"&&(opt.fast_patterns||!opt.dictionary.empty());
if(opt.fast_patterns&&!manual_patterns)fail("--fast-patterns is for a manual codec; select patterns-fast for pattern-only encoding");
if((force_patterns||manual_patterns)&&(opt.ultimate||opt.loss||opt.rng||opt.minify!="off"||opt.no_patterns))
 fail("Pattern/manual-pattern mode is lossless; turn off Ultimate, preprocessing and --no-patterns");
if(!opt.dictionary.empty()&&(opt.no_patterns||!opt.native.empty()||(codec=="auto"&&!level)))
 fail("Shared dictionary requires AUTO level 1+, patterns-fast, patterns or a compatible manual codec");
if((force_patterns||manual_patterns)&&opt.memory<128)fail("Pattern engine needs at least 128 MiB");
if(opt.short_limit&&opt.loss)fail("Short seed mode is lossless");
if(opt.print_seed&&!opt.short_limit)fail("--print-seed requires --short N to bound console output");
auto input=fs::u8path(a[1]);
if(hasfile)require_new_output(dest);
auto total=fs::file_size(input);
auto original_hash=filehash(input);
ifstream i(input,ios::binary);
if(!i)fail("Cannot open input");
Stage s(hasfile?dest.parent_path():fs::temp_directory_path());
Stage envelope(s.parent());
if(!force_patterns){
if(opt.ultimate){
 if(codec!="auto")fail("Ultimate requires AUTO");
 i.close();
 ultimate_pack(input,s,total,level,opt);
}else{
 ofstream o(s.path,ios::binary);
 if(!o)fail("Cannot open private seed stage: "+s.path.u8string());
 pack(i,o,input.filename().u8string(),total,level,codec,opt);
 o.close();
 if(!o)fail("Write failed");
 i.close();
}
if(opt.minify=="reversible"&&!opt.ultimate&&codec=="auto"&&level>0){
 Stage mini(s.parent());
 Options m=opt;m.ultimate=true;
 ultimate_pack(input,mini,total,level,m);
 if(fs::file_size(mini.path)<fs::file_size(s.path))s.select(mini);
}
if(opt.minify=="metadata"){
 metadata_candidate(input,s,total,level,codec,opt);
 if(opt.rng)cerr<<"Metadata mode skips raw shuffling and quantization\n";
}else preprocess_candidate(input,s,total,level,codec,opt);

// Build the verified SHA envelope as a separate, fresh file. Never copy it
// over the inner seed. Both streams are closed before final publication.
{
 ifstream seed(s.path,ios::binary);
 if(!seed)fail("Cannot open inner seed for verification");
 auto inner=header(seed);
 HashBuffer buf;ostream sink(&buf);
 restore(seed,sink,inner,opt);
 if(!sink||buf.count!=inner.total)fail("Reconstruction verification failed");
 auto expected=buf.hash.finish();
 if(filehash(input)!=original_hash||fs::file_size(input)!=total)fail("Input changed during encoding");
 if(!opt.loss&&(expected!=original_hash||inner.total!=total))fail("Lossless SHA-256 mismatch");
 seed.close();
 ofstream o(envelope.path,ios::binary);
 if(!o)fail("Cannot open fresh SHA envelope: "+envelope.path.u8string());
 write(o,"RNG\27",4);
 put(o,inner.name.size());write(o,inner.name.data(),inner.name.size());
 put(o,inner.total);put(o,total);
 write(o,reinterpret_cast<const char*>(original_hash.data()),32);
 write(o,reinterpret_cast<const char*>(expected.data()),32);
 auto mc=crc(~0u,reinterpret_cast<const char*>(original_hash.data()),32);
 putcrc(o,~crc(mc,reinterpret_cast<const char*>(expected.data()),32));
 ifstream f(s.path,ios::binary);
 if(!f)fail("Cannot open inner seed for SHA envelope");
 o<<f.rdbuf();
 o.close();
 if(!o||f.bad())fail("SHA envelope write failed");
 f.close();
}
} // legacy AUTO/manual/Ultimate candidate

Stage winner(s.parent());
bool pattern_won=false;
bool try_patterns=force_patterns||manual_patterns||(!opt.no_patterns&&codec=="auto"&&opt.native.empty()&&
                    (level>=6||(level>0&&(!opt.dictionary.empty()||opt.short_limit))));
if(try_patterns){
 bool fast=fast_only||manual_patterns;
 if(fast)cerr<<"Fast pattern path: one recipe pass, no transform or seeded brute-force search\n";
 auto run_pattern=[&](const B& dict,bool prefer_equal=false){
  Stage candidate(winner.parent());
  ifstream f(input,ios::binary);ofstream out(candidate.path,ios::binary);
  if(!f||!out)fail("Cannot open pattern stage");
  bool used=pat::pack(f,out,input.filename().u8string(),total,level,dict,opt,fast);
  out.close();if(!out)fail("Pattern stage write failed");f.close();
  // The fast pass can discover that no dictionary reference was useful.
  // Drop the unused digest without repeating the recipe search. Use a fresh
  // stage rather than reopening/truncating the candidate.
  if(fast&&!dict.empty()&&!used){
   Stage independent(winner.parent());
   ifstream src(candidate.path,ios::binary);auto h=header(src);
   if(src.get()!=1)fail("Invalid fast dictionary header");
   char digest[32];read(src,digest,sizeof(digest));
   ofstream dst(independent.path,ios::binary);
   write(dst,"RNG\30",4);put(dst,h.name.size());write(dst,h.name.data(),h.name.size());put(dst,h.total);dst.put(0);
   dst<<src.rdbuf();dst.close();if(!dst||src.bad())fail("Cannot remove unused dictionary digest");src.close();
   candidate.select(independent);
   cerr<<"No dictionary references; emitted self-contained seed\n";
  }
  auto size=fs::file_size(candidate.path);
  cerr<<(dict.empty()?"Self-contained pattern":"Shared pattern")<<" candidate: "<<size<<" bytes\n";
  if((pattern_won&&(size>fs::file_size(winner.path)||(size==fs::file_size(winner.path)&&!prefer_equal)))||
     (!force_patterns&&!pattern_won&&size>=fs::file_size(envelope.path)))return used;
  ifstream test(candidate.path,ios::binary);auto h=header(test);
  HashBuffer buf;ostream sink(&buf);restore(test,sink,h,opt);test.close();
  if(!sink||buf.count!=total||buf.hash.finish()!=original_hash||
     filehash(input)!=original_hash||fs::file_size(input)!=total)fail("Pattern verification failed");
  winner.select(candidate);pattern_won=true;return used;
 };
 if(force_patterns||manual_patterns||opt.memory>=128){
  if(fast){
   bool smart=false;auto dict=pat::dictionary(opt.dictionary,&smart);
   bool used=run_pattern(dict);
   if(smart&&used){cerr<<"Checking independent fast seed: shared lookup must save complete seed bytes\n";run_pattern({},true);}
  }
  else {run_pattern({});if(!opt.dictionary.empty())run_pattern(pat::dictionary(opt.dictionary));}
 }else cerr<<"Pattern search skipped: 128 MiB minimum memory\n";
}
auto& final=pattern_won?winner:envelope;
auto size=fs::file_size(final.path);
if(size>UINT64_MAX/4)fail("Seed too large for printable length calculation");
uint64_t chars=3+(size*4+2)/3;
cerr<<"Selected "<<(pattern_won?"pattern schema":"legacy SHA envelope")<<"; printable seed: "<<chars<<" characters\n";
if(opt.short_limit&&chars>opt.short_limit)
 fail("Shortest candidate is "+to_string(chars)+" characters; requested limit is "+to_string(opt.short_limit)+". No output created.");
if(hasfile){
 cerr<<"Publishing verified seed\n";
 if(opt.print_seed){
  ifstream b(final.path,ios::binary);if(!b)fail("Cannot open verified seed");
  ostringstream printable;encode(b,printable,pattern_won?"RO.":"RN.");b.close();
  final.publish(dest);cout<<printable.str();if(!cout)fail("Cannot print seed");
 }else final.publish(dest);
}else{
 ifstream b(final.path,ios::binary);
 if(!b)fail("Cannot open verified seed");
 encode(b,cout,pattern_won?"RO.":"RN.");
}
cerr<<total<<" original bytes; "<<size<<" binary seed bytes\n";
if(total)cerr<<fixed<<setprecision(2)<<"Size reduction: "<<100.0*(1.0-double(size)/double(total))<<"%\n";
#else
if(opt.fast_patterns||opt.print_seed)fail("Encoder-only option");
if (argc<2) {
    fail("Usage: rnggen SEED | --file SEEDFILE [--output FILE]");
}
bool verify=a[1]=="--verify", inspect=a[1]=="--inspect";
if(verify||inspect){a.erase(a.begin()+1);--argc;if(argc<2)fail("Missing seed");}
size_t j=1;ifstream f;istringstream b;istream* i;if(a[j]=="--file"){if(argc<3)fail("Missing seed file");f.open(fs::u8path(a[2]),ios::binary);if(!f)fail("Cannot open seed");i=&f;j=3;}else{b.str(decode(a[j++]));i=&b;}auto h=header(*i);if(inspect||verify){if(j!=argc)fail("Unexpected argument");if(inspect){cout<<"Format: RNG v"<<h.version<<"\nFilename: "<<h.name<<"\nStored output bytes: "<<h.total<<"\n";if(h.version==23){auto original_size=get(*i);Sha256::Digest a{},b{};read(*i,reinterpret_cast<char*>(a.data()),32);read(*i,reinterpret_cast<char*>(b.data()),32);cout<<"Original bytes: "<<original_size<<"\nOriginal SHA-256: "<<hexhash(a)<<"\nExpected SHA-256: "<<hexhash(b)<<"\n";getcrc(*i);h=header(*i);cout<<"Inner format: RNG v"<<h.version<<"\n";}if(h.version==24||h.version==25){int flags=i->get();if(flags<0||flags>1)fail("Invalid pattern flags");cout<<"Pattern schema: lossless SHA-256\n";if(flags){Sha256::Digest d{};read(*i,reinterpret_cast<char*>(d.data()),d.size());cout<<"Shared dictionary SHA-256: "<<hexhash(d)<<"\n";}else cout<<"Self-contained dictionary\n";}if(h.version==21){auto removed=get(*i);cout<<"Removed metadata bytes: "<<removed<<"\nReconstructed bytes: "<<h.total<<"\n";}if(h.version==20){auto units=get(*i),changed=get(*i);cout<<"Shuffle budget units (0.0001%): "<<units<<"\nChanged bytes: "<<changed<<"\n";}return 0;}struct NullBuffer:streambuf{streamsize xsputn(const char*,streamsize n) override{return n;} int overflow(int c) override{return traits_type::not_eof(c);}} nb;ostream sink(&nb);restore(*i,sink,h,opt);cout<<((h.version==23||h.version==24||h.version==25)?"Seed verified (SHA-256 and inner integrity)\n":"Seed verified (legacy integrity)\n");return 0;}auto dest=fs::u8path(h.name);if(j<argc){if(argc!=j+2||a[j]!="--output")fail("Expected --output FILE");dest=fs::u8path(a[j+1]);}require_new_output(dest);Stage s(dest.parent_path());ofstream o(s.path,ios::binary);restore(*i,o,h,opt);o.close();if(!o)fail("Write failed");s.publish(dest);cerr<<"Restored "<<dest.u8string()<<" ("<<h.total<<" bytes)\n";
#endif
if(opt.progress){double sec=chrono::duration<double>(chrono::steady_clock::now()-started).count();cerr<<fixed<<setprecision(3)<<"Elapsed: "<<sec<<" seconds\n";}return 0;}catch(const exception& e){cerr<<"Error: "<<e.what()<<'\n';return 1;}}
#ifdef _WIN32
// Wide entry point for Windows Unicode arguments.
int wmain(int argc,wchar_t** argv){vector<string>a;for(int j=0;j<argc;j++)a.push_back(fs::path(argv[j]).u8string());return run(move(a));}
#else
int main(int argc,char** argv){return run(vector<string>(argv,argv+argc));}
#endif
