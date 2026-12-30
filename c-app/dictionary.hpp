// Compact RNGDCT2 dictionaries. Included inside namespace pat after the
// existing pattern encoder/decoder. The expanded table is the canonical
// byte pool referenced by RNG v24 EXTERNAL records (offset + length).
constexpr size_t DICT_ENTRIES=32768;
constexpr char DICT_MAGIC[8]={'R','N','G','D','C','T','2','\0'};
struct DictInfo { bool structured=false; uint64_t stored=0; vector<size_t> lengths; };
B load_dictionary(const fs::path& p,DictInfo* info=nullptr){
 if(info)*info={};
 if(p.empty())return {};
 auto size=fs::file_size(p);
 if(!size||size>DICT_MAX)fail("Dictionary must be 1 byte to 32 MiB on disk");
 ifstream f(p,ios::binary);if(!f)fail("Cannot read dictionary");
 if(info)info->stored=size;
 char magic[8]={};bool structured=size>=8;
 if(structured){read(f,magic,8);structured=memcmp(magic,DICT_MAGIC,8)==0;}
 if(!structured){
  f.clear();f.seekg(0);B raw(static_cast<size_t>(size));read(f,raw.data(),raw.size());
  if(f.peek()!=EOF||f.bad())fail("Dictionary changed or read failed");
  return raw;
 }
 if(info)info->structured=true;
 uint64_t total=get(f),entries=get(f);
 if(total>DICT_MAX||entries>DICT_ENTRIES||(!total)!=(!entries))fail("Invalid dictionary table bounds");
 string meta;appendv(meta,total);appendv(meta,entries);
 vector<size_t> lengths;lengths.reserve(size_t(entries));uint64_t sum=0;
 for(uint64_t j=0;j<entries;++j){
  auto len=get(f);if(!len||len>16384||len>total-sum)fail("Invalid dictionary entry length");
  sum+=len;lengths.push_back(size_t(len));appendv(meta,len);
 }
 if(sum!=total)fail("Dictionary entry sizes do not match table");
 B pool;pool.reserve(size_t(total));Sha256 hash;hash.add(meta.data(),meta.size());
 for(uint64_t left=total;left;){
  auto n=get(f);int mode=f.get();auto stored=get(f);
  if(!n||n>4u*1024*1024||n>left||mode<0||mode>3||!stored||stored>n+64)fail("Invalid dictionary window");
  auto raw=mode==2?get(f):mode==3?n:stored;
  if(!raw||raw>n+64||(mode==0&&stored!=n))fail("Invalid dictionary recipe size");
  B payload(static_cast<size_t>(stored));read(f,payload.data(),payload.size());
  if(mode==2||mode==3){
   if(ZSTD_findFrameCompressedSize(payload.data(),payload.size())!=payload.size())fail("Invalid compressed dictionary window");
   B decoded(static_cast<size_t>(raw));auto ctx=ZSTD_createDCtx();if(!ctx)fail("Cannot allocate dictionary decoder");
   auto e=ZSTD_DCtx_setParameter(ctx,ZSTD_d_windowLogMax,23);
   auto z=ZSTD_isError(e)?e:ZSTD_decompressDCtx(ctx,decoded.data(),decoded.size(),payload.data(),payload.size());
   ZSTD_freeDCtx(ctx);if(ZSTD_isError(z)||z!=raw)fail("Invalid compressed dictionary data");
   payload=move(decoded);
  }
  if(mode==1||mode==2)payload=expand(string(payload.begin(),payload.end()),size_t(n),{});
  if(payload.size()!=n)fail("Invalid expanded dictionary window");
  hash.add(payload.data(),payload.size());pool.insert(pool.end(),payload.begin(),payload.end());left-=n;
 }
 Sha256::Digest digest{};read(f,reinterpret_cast<char*>(digest.data()),digest.size());
 if(f.peek()!=EOF||f.bad()||digest!=hash.finish())fail("Dictionary SHA-256 mismatch");
 if(info)info->lengths=move(lengths);
 return pool;
}
B dictionary(const fs::path& p,bool* smart){
 DictInfo info;auto bytes=load_dictionary(p,&info);if(smart)*smart=info.structured;return bytes;
}
void inspect_dictionary(const fs::path& p,bool all=false){
 DictInfo info;auto pool=load_dictionary(p,&info);
 cout<<"Dictionary format: "<<(info.structured?"RNGDCT2 shared pattern table":"legacy raw corpus")<<"\n";
 cout<<"Stored bytes: "<<info.stored<<"\nExpanded reference bytes: "<<pool.size()<<"\n";
 cout<<"Reference SHA-256: "<<hexhash(hashbytes(pool))<<"\n";
 if(info.structured){
  cout<<"Pattern entries: "<<info.lengths.size()<<"\n";
  size_t offset=0,shown=all?info.lengths.size():min<size_t>(info.lengths.size(),32);
  for(size_t j=0;j<shown;++j){cout<<"Pattern "<<j<<": offset "<<offset<<", "<<info.lengths[j]<<" bytes\n";offset+=info.lengths[j];}
  if(info.lengths.size()>shown)cout<<"... "<<info.lengths.size()-shown<<" more entries (use --all-patterns)\n";
 }
}
#ifdef ENCODER
namespace trainer {
constexpr size_t MAX_PATTERN=16384,SCAN=1024*1024,BANK=1u<<16;
constexpr array<size_t,10> sizes={16,32,64,128,256,512,1024,2048,4096,8192};
constexpr uint64_t BASE=0x9e3779b185ebca87ULL;
struct Entry{
 uint64_t key=0,offset=0,last_end=0;
 uint32_t source=0,last_source=0,occ=0,files=0,len=0;
};
struct Sketch{
 vector<Entry> entries;array<uint64_t,MAX_PATTERN+1> powers{};
 Sketch():entries((sizes.size()+1)*BANK){powers[0]=1;for(size_t i=1;i<powers.size();++i)powers[i]=powers[i-1]*BASE;}
 uint64_t fingerprint(const vector<uint64_t>& prefix,size_t i,size_t len) const{return prefix[i+len]-prefix[i]*powers[len];}
 void observe(uint64_t hash,size_t len,uint32_t file,uint64_t offset,size_t bank){
  uint64_t key=mix64(hash^mix64(len));
  auto& e=entries[bank*BANK+(key&(BANK-1))];
  if(e.occ&&e.key==key&&e.len==len){
   // Overlapping instances of a pattern do not count as distinct savings.
   if(e.last_source==file&&offset<e.last_end)return;
   if(e.last_source!=file){if(e.files<UINT32_MAX)++e.files;e.last_source=file;}
   if(e.occ<UINT32_MAX)++e.occ;
   e.last_end=offset+len;return;
  }
  // Bounded heavy-hitter sketch: collisions age out singleton candidates,
  // while recurring candidates resist replacement. No unbounded corpus map.
  if(e.occ>1){--e.occ;return;}
  e={key,offset,offset+len,file,file,1,1,uint32_t(len)};
 }
 void scan(const fs::path& path,uint32_t file,size_t scan_budget=0){
  ifstream in(path,ios::binary);if(!in)fail("Cannot open dictionary input");
  uint64_t total=fs::file_size(path),offset=0;
  B data;vector<uint64_t> prefix;
  const bool sampled=scan_budget&&total>scan_budget;
  const unsigned windows=sampled?unsigned(min<size_t>(8,max<size_t>(4,(scan_budget+SCAN-1)/SCAN))):1;
  const size_t span=sampled?min<size_t>(SCAN,max<size_t>(1,scan_budget/windows)):SCAN;
  unsigned window=0;uint64_t scanned=0;
  while(offset<total){
   size_t primary=size_t(min<uint64_t>(span,total-offset));
   size_t n=size_t(min<uint64_t>(primary+MAX_PATTERN,total-offset));
   data.resize(n);in.seekg(static_cast<streamoff>(offset));read(in,data.data(),n);
   prefix.resize(n+1);prefix[0]=0;for(size_t i=0;i<n;++i)prefix[i+1]=prefix[i]*BASE+(ubyte(data[i])+1);
   auto add=[&](size_t pos,size_t len,size_t bank){
    if(len>=12&&len<=MAX_PATTERN&&len<=n-pos)observe(fingerprint(prefix,pos,len),len,file,offset+pos,bank);
   };
   // Two families of anchor samples: byte-content anchors are independent of
   // file alignment; regular anchors also catch short aligned structures.
   for(size_t i=0;i<primary&&i+8<=n;++i){
    auto h=anchor_hash(data.data()+i);
    bool short_anchor=(h&15)==0||((offset+i)&63)==0;
    bool large=(h&127)==0||((offset+i)&511)==0;
    if(short_anchor)for(size_t j=0;j<4;++j)add(i,sizes[j],j);
    if(large)for(size_t j=4;j<sizes.size();++j)add(i,sizes[j],j);
    // Exact frame candidates (not audio decoding or interpretation).
    if(ubyte(data[i])==255&&i+4<=n&&(ubyte(data[i+1])&0xe0)==0xe0){
     size_t w=mp3frame(data.data()+i,n-i);
     if(w&&w<=4096&&w+4<=n-i&&mp3frame(data.data()+i+w,n-i-w)){
      add(i,16,0);add(i,32,1);add(i,64,2);add(i,w,sizes.size());
     }
    }
   }
   // Variable content-defined chunks, independent of physical file offset.
   size_t begin=0;uint64_t gear=0;
   for(size_t i=0;i<primary;++i){
    gear=(gear<<1)+mix64(uint64_t(ubyte(data[i]))+0x9e3779b97f4a7c15ULL);
    size_t len=i+1-begin;
    if(len>=MAX_PATTERN||(len>=512&&(gear&4095)==0)){add(begin,len,sizes.size());begin=i+1;gear=0;}
   }
   if(primary>begin)add(begin,primary-begin,sizes.size());
   if(offset==0&&total<=MAX_PATTERN)add(0,size_t(total),sizes.size());
   scanned+=primary;
   if(sampled){
    ++window;
    if(window==windows){cerr<<"Progress dictionary: sampled "<<scanned<<" / "<<total<<" bytes\n";break;}
    offset=(total-span)/(windows-1)*window;
   }else{
    offset+=primary;
    if((offset%(8u*1024*1024))==0||offset==total)cerr<<"Progress dictionary: scanned "<<offset<<" / "<<total<<" bytes\n";
   }
  }
  if(in.bad()||fs::file_size(path)!=total)fail("Dictionary input changed while scanning");
 }
};
// Estimate standalone cost to avoid spending dictionary bytes on patterns
// that a seed can already represent just as cheaply (e.g. a zero run).
size_t standalone(const B& b,ZSTD_CCtx* ctx,B& temp){
 size_t n=b.size();if(n<12)return n;
 unsigned a=ubyte(b[0]),d=(ubyte(b[1])-a)&255,q=(ubyte(b[2])-ubyte(b[1])-d)&255;
 bool ramp=true,quad=true;unsigned x=a,y=d;
 for(size_t j=0;j<n;++j){if(ubyte(b[j])!=((a+j*d)&255))ramp=false;if(ubyte(b[j])!=x)quad=false;x=(x+y)&255;y=(y+q)&255;if(!ramp&&!quad)break;}
 if(ramp||quad)return vsize(n*16)+(ramp?(d?2:1):3);
 // Whole-entry recurrence and short primitive period: cheap in the seed.
 if(n>=16&&n%4==0){uint32_t v=word(b.data());for(unsigned mode=0;mode<2;++mode){
  uint32_t st=v;bool ok=true;for(size_t i=0;i<n;i+=4){if(word(b.data()+i)!=st){ok=false;break;}st=mode?uint32_t(st*1664525u+1013904223u):step(st);}
  if(ok)return vsize(n*16)+4;
 }}
 for(size_t period=2;period<=min<size_t>(16,n/2);++period){
  if(b[0]==b[period]&&equal(b.begin()+period,b.end(),b.begin()))return vsize(n*16)+vsize(period)+period;
 }
 temp.resize(ZSTD_compressBound(n));auto z=ZSTD_compressCCtx(ctx,temp.data(),temp.size(),b.data(),n,1);
 return ZSTD_isError(z)?n:min(n,z);
}
struct Table { B pool;vector<size_t> lengths; };
string serialize(const Table& t){
 string meta;appendv(meta,t.pool.size());appendv(meta,t.lengths.size());for(auto n:t.lengths)appendv(meta,n);
 ostringstream out(ios::binary);write(out,DICT_MAGIC,8);write(out,meta.data(),meta.size());
 Sha256 hash;hash.add(meta.data(),meta.size());hash.add(t.pool.data(),t.pool.size());
 for(size_t pos=0;pos<t.pool.size();){
  size_t n=min<size_t>(4u*1024*1024,t.pool.size()-pos);
  B bytes(t.pool.begin()+pos,t.pool.begin()+pos+n);
  auto r=script(bytes,9,{}, {},true);
  B best=bytes;unsigned mode=0;size_t raw=0;
  auto metric=[&](size_t z,unsigned m,size_t uncompressed){return z+vsize(z)+(m==2?vsize(uncompressed):0);};
  auto offer=[&](B blob,unsigned m,size_t u){if(metric(blob.size(),m,u)<metric(best.size(),mode,raw)){best=move(blob);mode=m;raw=u;}};
  offer(B(r.bytes.begin(),r.bytes.end()),1,0);
  auto compressed=[&](const char* data,size_t len,unsigned m){
   B z(ZSTD_compressBound(len));auto count=ZSTD_compress(z.data(),z.size(),data,len,5);
   if(!ZSTD_isError(count)){z.resize(count);offer(move(z),m,len);}
  };
  compressed(r.bytes.data(),r.bytes.size(),2);compressed(bytes.data(),bytes.size(),3);
  put(out,n);out.put(char(mode));put(out,best.size());if(mode==2)put(out,raw);write(out,best.data(),best.size());pos+=n;
 }
 auto digest=hash.finish();write(out,reinterpret_cast<const char*>(digest.data()),digest.size());
 return out.str();
}
Table train(const vector<string>& sources,size_t target,size_t scan_budget=0,bool aio_rank=false){
 if(sources.empty()||sources.size()>65536)fail("Select 1..65536 dictionary source files");
 Sketch sketch;vector<fs::path> paths;paths.reserve(sources.size());
 for(size_t j=0;j<sources.size();++j){
  paths.push_back(fs::u8path(sources[j]));cerr<<"Progress dictionary: mining file "<<j+1<<"/"<<sources.size()<<"\n";
  sketch.scan(paths.back(),uint32_t(j),scan_budget);
 }
 vector<Entry> ranked;
 for(auto& e:sketch.entries)if(e.occ>=2&&(sources.size()==1||e.files>=2))ranked.push_back(e);
 // Cross-file reuse outranks repeated overlapping data from a single source.
 auto score=[&](const Entry& e){
  uint64_t uses=e.files>=2?e.files:min<uint32_t>(e.occ,8);
  if(aio_rank)return double(uses-1)*double(e.len-8);
  return double(uses)*double(e.len-8)/double(e.len+3);
 };
 sort(ranked.begin(),ranked.end(),[&](const Entry& a,const Entry& b){
  double x=score(a),y=score(b);if(x!=y)return x>y;if(a.len!=b.len)return a.len>b.len;return a.key<b.key;
 });
 cerr<<"Progress dictionary: "<<ranked.size()<<" recurring candidate patterns; ranking by expected savings\n";
 vector<Entry>().swap(sketch.entries);
 // Avoid scanning a gigantic pool for every candidate; the exact-match
 // anchor index is bounded and any missed redundancy is compressed later.
 vector<uint32_t> index(1u<<20);Table t;size_t estimate=64;
 unique_ptr<ZSTD_CCtx,decltype(&ZSTD_freeCCtx)> ctx(ZSTD_createCCtx(),&ZSTD_freeCCtx);
 if(!ctx)fail("Cannot allocate dictionary trainer");
 B temp;size_t examined=0;uint32_t open=UINT32_MAX;ifstream in;
 for(const auto& e:ranked){
  if(t.lengths.size()>=DICT_ENTRIES||estimate>=target||examined>=(scan_budget&&!aio_rank?16384u:65536u))break;
  ++examined;
  if(e.len>DICT_MAX-t.pool.size())continue;
  if(open!=e.source){in.close();in.clear();in.open(paths[e.source],ios::binary);if(!in)fail("Cannot reopen dictionary input");open=e.source;}
  B b(e.len);in.clear();in.seekg(static_cast<streamoff>(e.offset));read(in,b.data(),b.size());
  uint64_t fp=0;for(char c:b)fp=fp*BASE+(ubyte(c)+1);
  if(mix64(fp^mix64(e.len))!=e.key)fail("Dictionary source changed during training");
  auto bucket=anchor_hash(b.data())&(index.size()-1);auto prev=index[bucket];
  if(prev&&size_t(prev-1)+b.size()<=t.pool.size()&&equal(b.begin(),b.end(),t.pool.data()+prev-1))continue;
  size_t cost=standalone(b,ctx.get(),temp);
  size_t reference=vsize(uint64_t(e.len)*16)+vsize(t.pool.size())+1;
  uint64_t uses=e.files>=2?e.files:min<uint32_t>(e.occ,8);
  if(cost<=reference||uses*(cost-reference)<=cost+vsize(e.len))continue;
  size_t entryCost=cost+vsize(e.len);
  if(entryCost>target-estimate)continue;
  size_t offset=t.pool.size();t.pool.insert(t.pool.end(),b.begin(),b.end());t.lengths.push_back(b.size());estimate+=entryCost;
  for(size_t k=offset;k+8<=t.pool.size();++k)index[anchor_hash(t.pool.data()+k)&(index.size()-1)]=uint32_t(k+1);
  if((t.lengths.size()&1023)==0)cerr<<"Progress dictionary: "<<t.lengths.size()<<" patterns selected\n";
 }
 return t;
}
} // namespace trainer
void build_smart_dictionary(const fs::path& dest,const vector<string>& sources,size_t target){
 require_new_output(dest);Stage stage(dest.parent_path());
 cerr<<"Training shared pattern dictionary, "<<target<<" byte on-disk budget\n";
 auto table=trainer::train(sources,target);auto packed=trainer::serialize(table);
 while(packed.size()>target&&!table.lengths.empty()){
  // Conservative shrink-to-fit, rerendering only the selected table.
  size_t keep=max<size_t>(1,table.lengths.size()*target/packed.size());
  keep=min(keep,table.lengths.size()-1);
  while(table.lengths.size()>keep){table.pool.resize(table.pool.size()-table.lengths.back());table.lengths.pop_back();}
  packed=trainer::serialize(table);
 }
 if(packed.size()>target)fail("Dictionary budget too small");
 ofstream out(stage.path,ios::binary);write(out,packed.data(),packed.size());out.close();if(!out)fail("Dictionary write failed");
 DictInfo info;auto check=load_dictionary(stage.path,&info);
 if(check!=table.pool||info.lengths!=table.lengths)fail("Dictionary reconstruction verification failed");
 stage.publish(dest);
 cerr<<"Progress dictionary: complete\n";
 cerr<<"Smart dictionary: "<<table.lengths.size()<<" reusable patterns, "<<table.pool.size()<<" expanded reference bytes, "<<packed.size()<<" stored bytes\n";
 if(table.lengths.empty())cerr<<"No sufficiently beneficial recurring patterns found. Use legacy raw mode for a reference corpus.\n";
 cerr<<"Dictionary reference SHA-256 "<<hexhash(hashbytes(table.pool))<<"\n";
}
#endif
