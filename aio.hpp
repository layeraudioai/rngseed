#pragma once
// All-in-one corpus optimizer. Included only by the encoder after the codecs.
#include <cmath>
#include <map>
#include <set>
#include <cctype>
#if defined(__linux__)
#include <sys/syscall.h>
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#endif
int run(vector<string> a);

namespace aio {
struct Settings {
 Options opt;
 int level=12;
 size_t kib=1024;
 bool exhaustive=false,legacy_seeds=false;
};
struct Sample {
 double entropy=0,repeat=0,zero=0;
 string group;
};
Sample sample(const fs::path& path,uint64_t total){
 ifstream in(path,ios::binary);if(!in)fail("Cannot sample input");
 array<uint64_t,256> counts{};unsigned long long n=0,words=0,repeats=0;
 set<uint64_t> known; B b;
 const uint64_t window=32768, span=min(window,total);
 for(unsigned k=0;k<4&&span;++k){
  uint64_t offset=(total-span)/3*k;
  if(k&&offset==0)break;
  in.clear();in.seekg(static_cast<streamoff>(offset));b.resize(size_t(span));read(in,b.data(),b.size());
  for(char c:b){++counts[ubyte(c)];++n;}
  for(size_t j=0;j+8<=b.size();j+=8){
   uint64_t v=0;for(unsigned x=0;x<8;++x)v=(v<<8)|ubyte(b[j+x]);
   ++words;if(!known.insert(v).second)++repeats;
  }
 }
 Sample s;
 if(n){for(auto count:counts)if(count){double p=double(count)/double(n);s.entropy-=p*log2(p);}s.zero=double(counts[0])/double(n);}
 if(words)s.repeat=double(repeats)/double(words);
 s.group=total==0?"empty":s.repeat>0.35||s.zero>0.35?"repeating":s.entropy>7.65?"high-entropy":s.entropy<5.5?"structured":"mixed";
 return s;
}
struct Source {
 fs::path input,seed;
 uint64_t size=0,best=0;
 Sha256::Digest hash{};
 Sample stats;
 string choice;
};
struct Trial {
 string codec;
 int level;
 bool deep=false;
 string key()const{return codec+"@"+to_string(level)+(deep?"+chain":"");}
};
struct SharedMode {
 int level;
 bool fast;
 string key()const{return string(fast?"fast@":"full@")+to_string(level);}
};
struct Score {
 double sum=0;size_t n=0;
 double mean()const{return n?sum/n:1.0;}
};
using Scores=map<string,map<string,Score>>;
void verify(const fs::path& seed,const Source& src,const Options& opt){
 ifstream in(seed,ios::binary);if(!in)fail("Cannot open AIO candidate");
 auto h=header(in);if(h.total!=src.size||h.name!=src.input.filename().u8string())fail("AIO candidate metadata mismatch");
 HashBuffer buf;ostream sink(&buf);restore(in,sink,h,opt);
 if(!sink||buf.count!=src.size||buf.hash.finish()!=src.hash)fail("AIO candidate SHA-256 mismatch");
}
void replace_private(const fs::path& from,const fs::path& to){
 if(fs::exists(to))fs::remove(to);
 fs::rename(from,to);
}
uint64_t plus(uint64_t a,uint64_t b){if(b>UINT64_MAX-a)fail("Package size overflow");return a+b;}
string folded(string s){for(char& c:s)c=char(tolower(static_cast<unsigned char>(c)));return s;}
bool same_name(const fs::path& a,const fs::path& b){
#ifdef _WIN32
 return CompareStringOrdinal(a.c_str(),-1,b.c_str(),-1,TRUE)==CSTR_EQUAL;
#else
 return folded(a.u8string())==folded(b.u8string());
#endif
}
fs::path seed_name(const fs::path& in,const vector<Source>& prior){
 auto base=in.filename().u8string();
 for(size_t j=1;;++j){
  auto name=fs::u8path(base+(j==1?"":" ("+to_string(j)+")")+".rngseed");
  if(none_of(prior.begin(),prior.end(),[&](const Source& s){return same_name(s.seed,name);}))return name;
 }
}
void save_dict(const fs::path& path,const pat::trainer::Table& t,const string& blob){
 ofstream out(path,ios::binary);write(out,blob.data(),blob.size());out.close();if(!out)fail("Cannot write AIO dictionary");
 pat::DictInfo info;auto check=pat::load_dictionary(path,&info);
 if(check!=t.pool||info.lengths!=t.lengths)fail("AIO dictionary verification failed");
}
string fit(pat::trainer::Table& t,size_t target){
 auto blob=pat::trainer::serialize(t);
 while(blob.size()>target&&!t.lengths.empty()){
  size_t keep=min(t.lengths.size()-1,t.lengths.size()*target/blob.size());
  while(t.lengths.size()>keep){t.pool.resize(t.pool.size()-t.lengths.back());t.lengths.pop_back();}
  blob=pat::trainer::serialize(t);
 }
 if(blob.size()>target)fail("AIO dictionary cannot fit budget");
 return blob;
}
void publish_package(const fs::path& src,const fs::path& dest){
 require_new_output(dest);
#ifdef _WIN32
 for(unsigned n=0;;++n){
  if(MoveFileExW(src.c_str(),dest.c_str(),0))return;
  auto e=GetLastError();
  if(n<5&&(e==ERROR_SHARING_VIOLATION||e==ERROR_LOCK_VIOLATION||e==ERROR_ACCESS_DENIED)){
   this_thread::sleep_for(chrono::milliseconds(40u<<n));continue;
  }
  throw fs::filesystem_error("Cannot publish AIO folder (no overwrite)",src,dest,error_code(e,system_category()));
 }
#elif defined(__linux__) && defined(SYS_renameat2)
 // RENAME_NOREPLACE: never replace another process's newly created folder.
 if(syscall(SYS_renameat2,AT_FDCWD,src.c_str(),AT_FDCWD,dest.c_str(),1u)==0)return;
 throw fs::filesystem_error("Cannot publish AIO folder (no overwrite)",src,dest,error_code(errno,generic_category()));
#else
 (void)src;fail("Atomic no-overwrite directory publication is unavailable on this platform");
#endif
}
// Fast AIO does not invoke the public encoder recursively. It compares
// short sample recipes, writes only the best predicted full-file candidate(s)
// and retains the original SHA-256 envelope semantics.
struct Probe {double pattern=1.0,standard=1.0;};
int quick_level(int l){return min(l,l>=12?7:5);}
int recipe_level(int l){return l>=12?7:l>=6?5:1;}
Probe probe(const Source& src,int level){
 if(!src.size)return {0,0};
 const uint64_t span=min<uint64_t>(65536,src.size);
 unsigned windows=src.size<=span?1:src.size<=span*2?2:4;
 ifstream f(src.input,ios::binary);if(!f)fail("Cannot sample AIO file");
 uint64_t input=0,patterns=0,standard=0;
 for(unsigned j=0;j<windows;++j){
  uint64_t offset=windows==1?0:((src.size-span)/(windows-1))*j;
  offset-=offset%8;
  B data(size_t(span),0);f.clear();f.seekg(static_cast<streamoff>(offset));read(f,data.data(),data.size());
  auto r=pat::script(data,level,{}, {},true);
  B tmp(ZSTD_compressBound(max(data.size(),r.bytes.size())));
  auto z=ZSTD_compress(tmp.data(),tmp.size(),r.bytes.data(),r.bytes.size(),recipe_level(level));
  patterns+=min<uint64_t>(r.bytes.size(),ZSTD_isError(z)?r.bytes.size():z+pat::vsize(r.bytes.size()));
  auto c=quick_level(level);
  z=c?ZSTD_compress(tmp.data(),tmp.size(),data.data(),data.size(),1+(c-1)*18/11):data.size();
  standard+=min<uint64_t>(data.size(),ZSTD_isError(z)?data.size():z);
  input+=data.size();
 }
 return {double(patterns)/input,double(standard)/input};
}
void quick_write(const Source& src,const fs::path& out,const Trial& t,const Settings& s){
 ifstream in(src.input,ios::binary);ofstream o(out,ios::binary);
 if(!in||!o)fail("Cannot open AIO private seed stage");
 auto name=src.input.filename().u8string();
 if(t.codec=="patterns-fast")pat::pack(in,o,name,src.size,t.level,{},s.opt,true,nullptr,recipe_level(t.level));
 else{
  // Same v23 envelope as the ordinary encoder, with the trusted original
  // digest written before streaming the inner v14 seed. Final decoding
  // verifies both digests against the initially hashed source.
  write(o,"RNG\27",4);put(o,name.size());write(o,name.data(),name.size());put(o,src.size);put(o,src.size);
  const char* hash=reinterpret_cast<const char*>(src.hash.data());
  write(o,hash,32);write(o,hash,32);
  auto mc=crc(~0u,hash,32);putcrc(o,~crc(mc,hash,32));
  pack(in,o,name,src.size,t.level,t.codec,s.opt);
 }
 o.close();if(!o)fail("AIO seed write failed");
}
// RNG v25: conventional Zstd windows can refer to the same verified RNGDCT2
// pool, without turning unshared bytes into literal recipe records. Each
// dictionary window must beat a plain Zstd window at the same effort.
bool shared_zstd_write(const Source& src,const fs::path& path,const B& dict,const Settings& s){
 if(dict.empty()||s.level==0)return false;
 ifstream in(src.input,ios::binary);ofstream out(path,ios::binary);
 if(!in||!out)fail("Cannot open shared Zstd candidate");
 auto name=src.input.filename().u8string();
 write(out,"RNG\31",4);put(out,name.size());write(out,name.data(),name.size());put(out,src.size);
 out.put(1);auto dh=pat::hashbytes(dict);write(out,reinterpret_cast<const char*>(dh.data()),dh.size());
 unique_ptr<ZSTD_CCtx,decltype(&ZSTD_freeCCtx)> ctx(ZSTD_createCCtx(),&ZSTD_freeCCtx);
 if(!ctx)fail("Cannot allocate shared Zstd encoder");
 int level=1+(max(1,quick_level(s.level))-1)*18/11;
 // Use the same chunk size as conventional encoding, so the dictionary
 // candidate does not claim savings simply from a different window size.
 uint64_t left=src.size;bool used=false;Sha256 hash;
 while(left){
  size_t n=size_t(min<uint64_t>(CHUNK,left));B data(n);read(in,data.data(),n);hash.add(data.data(),n);
  B plain(ZSTD_compressBound(n)),shared(plain.size());
  auto a=ZSTD_compressCCtx(ctx.get(),plain.data(),plain.size(),data.data(),n,level);
  auto b=ZSTD_compress_usingDict(ctx.get(),shared.data(),shared.size(),data.data(),n,dict.data(),dict.size(),level);
  if(ZSTD_isError(a)||a>=n){
   // Represent incompressible data as an existing v24 literal recipe.
   string literal;pat::appendv(literal,uint64_t(n)*16);literal.append(data.data(),n);
   if(!ZSTD_isError(b)&&b+pat::vsize(n)<literal.size()){put(out,n);out.put(6);put(out,b);put(out,n);write(out,shared.data(),b);used=true;}
   else{put(out,n);out.put(0);put(out,literal.size());write(out,literal.data(),literal.size());}
  }else{
   bool ref=!ZSTD_isError(b)&&b<a;auto z=ref?b:a;
   put(out,n);out.put(ref?6:7);put(out,z);put(out,n);write(out,ref?shared.data():plain.data(),z);used|=ref;
  }
  left-=n;
 }
 if(in.peek()!=EOF||in.bad())fail("Shared Zstd input changed");
 auto digest=hash.finish();write(out,reinterpret_cast<const char*>(digest.data()),digest.size());
 out.close();if(!out)fail("Shared Zstd write failed");
 return used;
}

void independent_fast(Source& src,const fs::path& dir,const Settings& s,Scores& learned){
 auto& profile=learned[src.stats.group];
 const int level=quick_level(s.level);
 Trial pattern{"patterns-fast",s.level,false},standard{level?"zstd":"raw",level,false};
 // Tiny/empty files need no sampled full-file tournament.
 auto q=probe(src,s.level);
 cerr<<"AIO sample "<<src.input.filename().u8string()<<": pattern "<<q.pattern<<", "<<standard.codec<<" "<<q.standard<<" estimated ratios\n";
 auto estimate=[&](const Trial& t,double ratio){
  auto it=profile.find(t.key());if(it==profile.end())return ratio;
  double prior=it->second.mean();return ratio*0.85+prior*0.15;
 };
 double p=estimate(pattern,q.pattern),z=estimate(standard,q.standard);
 // If both estimates are incompressible, conventional Zstd/raw is cheaper
 // than a full procedural scan. For near ties test at most one challenger.
 bool choose_pattern=p<z || (p==z&&src.size<256);
 if(q.pattern>=0.98&&q.standard>=0.98&&src.size>=256)choose_pattern=false;
 Trial first=choose_pattern?pattern:standard,second=choose_pattern?standard:pattern;
 auto target=dir/src.seed;bool have=false;
 auto evaluate=[&](const Trial& t){
  Stage stage(dir.parent_path());cerr<<"Progress AIO test "<<src.input.filename().u8string()<<": "<<t.key()<<"\n";
  try{
   quick_write(src,stage.path,t,s);
   auto bytes=fs::file_size(stage.path);
   auto& v=profile[t.key()];v.sum+=double(bytes)/double(max<uint64_t>(src.size,1));++v.n;
   if(!have||bytes<src.best){replace_private(stage.path,target);src.best=bytes;src.choice=t.key();have=true;}
  }catch(const exception& e){cerr<<"AIO fast trial failed: "<<e.what()<<"\n";}
 };
 if(!profile.empty())cerr<<"AIO learned preference for "<<src.stats.group<<": "<<first.key()<<" (sample + previous observations)\n";
 evaluate(first);
 bool close_scores=min(p,z)>0&&max(p,z)<=min(p,z)*1.10;
 bool useful=min(q.pattern,q.standard)<0.98;
 if(!have||(close_scores&&useful&&src.best>128))evaluate(second);
 if(!have)evaluate({"raw",0,false});
 if(!have)fail("No AIO seed for "+src.input.u8string());
 // Winning package is independently decoded and checked once at publication.
 cerr<<"AIO independent winner: "<<src.choice<<" = "<<src.best<<" bytes\n";
}

void independent(Source& src,const fs::path& dir,const Settings& s,Scores& learned){
 auto& profile=learned[src.stats.group];
 vector<Trial> trials;set<string> keys;
 auto add=[&](string c,int l,bool deep=false){Trial t{move(c),l,deep};if(keys.insert(t.key()).second)trials.push_back(move(t));};
 int l=s.level,normal=min(l,12);
 add("raw",0);add("patterns-fast",l);add("patterns",s.exhaustive?l:normal);
 if(l){
  add("lz4",normal);add("zstd",normal);
  if(src.stats.group!="high-entropy"||src.size<=8u*1024*1024||s.exhaustive)add("lzma2",min(normal,8));
  if(src.stats.group!="high-entropy"||s.exhaustive){add("context",normal);add("hybrid",normal);add("procedural",normal);}
  if(s.exhaustive){add("auto",l);add("auto",l,true);add("zstd",l);add("lzma2",l);add("patterns",min(l,9));}
 }
 // Previously measured normalized costs order the baseline trials. Unseen
 // configs remain eligible, and a learned winner gets extra level variants.
 stable_sort(trials.begin(),trials.end(),[&](const Trial& a,const Trial& b){
  auto ia=profile.find(a.key()),ib=profile.find(b.key());
  double x=ia==profile.end()?1.0:ia->second.mean(),y=ib==profile.end()?1.0:ib->second.mean();
  return x<y;
 });
 if(!profile.empty()&&l){
  auto best=min_element(profile.begin(),profile.end(),[](const auto& a,const auto& b){return a.second.mean()<b.second.mean();});
  auto at=best->first.find('@');string c=best->first.substr(0,at);
  if(c!="raw"&&c!="auto"){add(c,max(1,l/2));add(c,l);}
  cerr<<"AIO learned preference for "<<src.stats.group<<": "<<best->first<<"\n";
 }
 auto target=dir/src.seed;
 Trial winner{"raw",0,false};bool have=false;
 auto evaluate=[&](const Trial& t){
  Stage attempt_stage(dir.parent_path());auto attempt=attempt_stage.path;
  cerr<<"Progress AIO test "<<src.input.filename().u8string()<<": "<<t.key()<<"\n";
  vector<string> args={"rngenc",src.input.u8string(),to_string(t.level),"--codec",t.codec,"--file",attempt.u8string(),"--threads",to_string(s.opt.threads),"--memory",to_string(s.opt.memory),"--progress"};
  if(t.deep){args.push_back("--ultimate");args.push_back("--depth");args.push_back("3");}
  if(t.codec=="auto"&&!t.deep)args.push_back("--no-patterns");
  if(::run(move(args))!=0){cerr<<"AIO trial unavailable; continuing\n";return;}
  auto bytes=fs::file_size(attempt);
  auto& score=profile[t.key()];score.sum+=double(bytes)/double(max<uint64_t>(src.size,1));++score.n;
  if(!have||bytes<src.best){
   verify(attempt,src,s.opt);replace_private(attempt,target);src.best=bytes;winner=t;src.choice=t.key();have=true;
  }
 };
 for(const auto& t:trials)evaluate(t);
 if(!have)fail("No verified AIO seed for "+src.input.u8string());
 if(l&&winner.codec!="raw"&&winner.codec!="auto"){
  vector<Trial> refinement={{winner.codec,max(1,l/2),false},{winner.codec,l,false}};
  for(const auto& t:refinement)if(keys.insert(t.key()).second)evaluate(t);
 }
 cerr<<"AIO independent winner: "<<src.choice<<" = "<<src.best<<" bytes\n";
}
void run_aio(const vector<string>& a){
 if(a.size()<5)fail("Usage: rngenc --aio NEW_FOLDER [--dict-limit-kib N] [--level N] [--threads N] [--memory N] [--exhaustive] [--legacy-seeds] -- FILE [FILE ...]");
 Settings s;s.opt.progress=true;set<string> seen;size_t j=3;
 for(;j<a.size()&&a[j]!="--";++j){
  string key=a[j];if(!seen.insert(key).second)fail("Duplicate AIO argument");
  if(key=="--exhaustive"){s.exhaustive=true;continue;}
  if(key=="--legacy-seeds"){s.legacy_seeds=true;continue;}
  if(key!="--level"&&key!="--dict-limit-kib"&&key!="--threads"&&key!="--memory")fail("Unknown AIO option: "+key);
  if(++j>=a.size()||a[j].empty()||a[j].find_first_not_of("0123456789")!=string::npos)fail("Invalid AIO numeric option");
  auto v=stoull(a[j]);
  if(key=="--level"&&v<=20)s.level=int(v);
  else if(key=="--dict-limit-kib"&&v>=16&&v<=32768)s.kib=size_t(v);
  else if(key=="--threads"&&v>=1&&v<=256)s.opt.threads=unsigned(v);
  else if(key=="--memory"&&v>=256&&v<=1048576)s.opt.memory=v;
  else fail("AIO option out of range (memory must be at least 256 MiB)");
 }
 if(j==a.size()||++j==a.size())fail("AIO requires -- followed by source files");
 if(a.size()-j>65536)fail("Too many AIO source files");
 auto dest=fs::absolute(fs::u8path(a[2])).lexically_normal();
 if(dest.filename().empty()||!fs::is_directory(dest.parent_path()))fail("Choose a new AIO folder inside an existing parent directory");
 require_new_output(dest);
 vector<Source> files;vector<string> paths;uint64_t original=0;
 for(;j<a.size();++j){
  Source src;src.input=fs::absolute(fs::u8path(a[j])).lexically_normal();
  if(!fs::is_regular_file(src.input))fail("Not a regular source file: "+src.input.u8string());
  src.seed=seed_name(src.input,files);src.size=fs::file_size(src.input);src.hash=filehash(src.input);src.stats=sample(src.input,src.size);
  original=plus(original,src.size);paths.push_back(src.input.u8string());files.push_back(move(src));
 }
 Stage workspace(dest.parent_path());auto base=workspace.dir/"independent";fs::create_directory(base);
 cerr<<"AIO lossless optimizer: "<<files.size()<<" files; level "<<s.level<<"; dictionary cap "<<s.kib<<" KiB\n";
 cerr<<"AIO measures complete seed and dictionary bytes; preprocessing disabled\n";
 cerr<<(s.exhaustive?"AIO exhaustive search: full codec and dictionary trials":"AIO fast search: bounded samples, one or two full encodes per file (raw recovery only if needed), up to two dictionary profiles")<<"\n";
 pat::trainer::Table empty;auto empty_blob=pat::trainer::serialize(empty);save_dict(base/"shared.rngdict",empty,empty_blob);
 Scores learned;uint64_t baseline=empty_blob.size();size_t index=0;
 for(auto& src:files){
  cerr<<"Progress AIO independent "<<++index<<"/"<<files.size()<<": "<<src.stats.group<<" entropy="<<src.stats.entropy<<" repeated="<<src.stats.repeat<<"\n";
  if(s.exhaustive)independent(src,base,s,learned);else independent_fast(src,base,s,learned);
  baseline=plus(baseline,src.best);
 }
 auto best=base;uint64_t best_total=baseline;size_t best_patterns=0,best_shared=0;
 cerr<<"AIO independent package: "<<baseline<<" bytes (including empty dictionary)\n";
 // Mine once, then compare smaller ranked prefixes of the same table.
 pat::trainer::Table table;
 const bool train=s.exhaustive||any_of(files.begin(),files.end(),[](const Source& f){return f.best>128;});
 if(train){
  size_t scan_budget=s.exhaustive?0:max<size_t>(128u*1024,min<size_t>(8u*1024*1024,96u*1024*1024/files.size()));
  if(scan_budget)cerr<<"AIO fast dictionary: up to "<<scan_budget<<" sampled bytes per file\n";
  table=pat::trainer::train(paths,s.kib*1024,scan_budget,true);
 }else cerr<<"AIO fast dictionary skipped: all independent seeds are already compact; use Exhaustive to search anyway\n";
 // Keep just content digests of tried dictionary profiles, rather than
 // retaining a serialized copy of every candidate in memory.
 auto fingerprint=[](const string& bytes){Sha256 hash;hash.add(bytes.data(),bytes.size());return hash.finish();};
 set<Sha256::Digest> tested;tested.insert(fingerprint(empty_blob));
 // Compare fractions of the actual learned size, not merely the user cap:
 // a 20 KiB table under a 1 MiB cap should still get small-table trials.
 auto full_blob=fit(table,s.kib*1024);
 size_t full_size=full_blob.size();
 cerr<<"AIO learned dictionary: "<<table.lengths.size()<<" patterns, "<<table.pool.size()<<" expanded bytes, "<<full_size<<" stored bytes\n";
 vector<size_t> caps={full_size};
 if(!s.exhaustive&&full_size>=16u*1024)caps.push_back(max<size_t>(4u*1024,full_size/4));
 if(s.exhaustive){caps.push_back(max<size_t>(64,full_size/2));caps.push_back(max<size_t>(64,full_size/4));caps.push_back(max<size_t>(64,full_size/16));}
 if(s.exhaustive){caps.push_back(max<size_t>(64,full_size/4*3));caps.push_back(max<size_t>(64,full_size/8));}
 for(auto& cap:caps)cap=min(cap,full_size);
 sort(caps.begin(),caps.end(),greater<size_t>());caps.erase(unique(caps.begin(),caps.end()),caps.end());
 for(auto cap:caps){
  auto blob=cap==full_size?move(full_blob):fit(table,cap);
  if(table.lengths.empty()||!tested.insert(fingerprint(blob)).second)continue;
  auto trial=workspace.dir/("dictionary-"+to_string(cap));fs::create_directory(trial);
  auto dict=trial/"shared.rngdict";save_dict(dict,table,blob);
  uint64_t sum=blob.size();size_t shared=0;Scores shared_learning;size_t shared_index=0;
  auto fast_index=pat::external_index(table.pool,true);
  cerr<<"Progress AIO dictionary profile "<<cap<<" byte target: "<<blob.size()<<" stored bytes, "<<table.lengths.size()<<" patterns\n";
  for(const auto& src:files){
   uint64_t smallest=src.best;auto target=trial/src.seed;bool used_winner=false;
   cerr<<"Progress AIO shared file "<<++shared_index<<"/"<<files.size()<<": "<<src.input.filename().u8string()<<"\n";
   if(!s.exhaustive&&src.best<=128){fs::copy_file(base/src.seed,target);sum=plus(sum,src.best);continue;}
   auto& profile=shared_learning[src.stats.group];
   vector<SharedMode> modes;set<string> mode_keys;
   auto add=[&](int level,bool fast){SharedMode m{level,fast};if(mode_keys.insert(m.key()).second)modes.push_back(m);};
   int full=s.exhaustive?s.level:min(s.level,12);
   add(s.level,true);if(s.exhaustive)add(full,false);
   if(s.exhaustive&&s.level>1){add(s.level/2,false);add(s.level/2,true);}
   // Use the previous files' relative savings to suggest one extra level
   // for the most useful mode; do not skip the original 4.2.0.1 candidates.
   if(s.exhaustive&&!profile.empty()&&s.level>1){
    auto learned_best=min_element(profile.begin(),profile.end(),
      [](const auto& a,const auto& b){return a.second.mean()<b.second.mean();});
    if(learned_best->second.mean()<1.0){
     bool fast=learned_best->first.rfind("fast@",0)==0;
     if(!fast&&s.level>12)add(s.level,false);
     add(s.level/2,fast);
     cerr<<"AIO learned shared preference for "<<src.stats.group<<": "<<learned_best->first<<"\n";
    }
   }
   stable_sort(modes.begin(),modes.end(),[&](const SharedMode& a,const SharedMode& b){
    auto ia=profile.find(a.key()),ib=profile.find(b.key());
    return (ia==profile.end()?1.0:ia->second.mean())<(ib==profile.end()?1.0:ib->second.mean());
   });
   SharedMode winner{full,false};
   auto evaluate=[&](const SharedMode& mode){
    Stage candidate_stage(workspace.dir);auto candidate=candidate_stage.path;
    try{
     cerr<<"Progress AIO shared test "<<src.input.filename().u8string()<<": "<<mode.key()<<"\n";
     ifstream in(src.input,ios::binary);ofstream out(candidate,ios::binary);
     if(!in||!out)fail("Cannot open shared candidate");
     bool used=pat::pack(in,out,src.input.filename().u8string(),src.size,mode.level,table.pool,s.opt,mode.fast,mode.fast?&fast_index:nullptr,mode.fast?recipe_level(mode.level):0);
     out.close();in.close();if(!out)fail("Cannot write shared candidate");
     auto n=fs::file_size(candidate);
     cerr<<"AIO shared "<<src.input.filename().u8string()<<" "<<mode.key()<<": "<<n<<" bytes"<<(used?"":" (no references)")<<"\n";
     if(used&&n<smallest){
      if(s.exhaustive){Options opt=s.opt;opt.dictionary=dict;verify(candidate,src,opt);}
      replace_private(candidate,target);smallest=n;used_winner=true;winner=mode;
     }
     auto& score=profile[mode.key()];
     score.sum+=used?double(min(n,src.best))/double(max<uint64_t>(1,src.best)):1.0;
     ++score.n;
    }catch(const exception& e){cerr<<"AIO shared trial skipped: "<<e.what()<<"\n";}
   };
   // Try a shared conventional compressor as well as the pattern
   // engine; use just Zstd on a smaller fast profile if a dictionary
   // has already won. Otherwise also try smaller pattern recipes.
   if(s.exhaustive||cap==full_size||s.legacy_seeds||best==base)for(const auto& mode:modes)evaluate(mode);
   if(!s.legacy_seeds&&s.level>0){
    try{
     Stage candidate(workspace.dir);
     cerr<<"Progress AIO shared Zstd "<<src.input.filename().u8string()<<"\n";
     bool used=shared_zstd_write(src,candidate.path,table.pool,s);
     auto n=fs::file_size(candidate.path);
     cerr<<"AIO shared Zstd candidate: "<<n<<" bytes"<<(used?"":" (no benefit)")<<"\n";
     if(used&&n<smallest){
      if(s.exhaustive){Options opt=s.opt;opt.dictionary=dict;verify(candidate.path,src,opt);}
      replace_private(candidate.path,target);smallest=n;used_winner=true;
     }
    }catch(const exception& e){cerr<<"AIO shared Zstd trial skipped: "<<e.what()<<"\n";}
   }
   // A measured shared winner gets one extra lower level and, if it was
   // capped, the requested full level. Retain only verified strict wins.
   if(s.exhaustive&&used_winner&&smallest>128&&s.level>1){
    vector<SharedMode> refine={{s.level/2,winner.fast},{s.level,winner.fast}};
    for(const auto& mode:refine)if(mode_keys.insert(mode.key()).second)evaluate(mode);
   }
   if(!used_winner)fs::copy_file(base/src.seed,target);else ++shared;
   sum=plus(sum,smallest);
  }
  cerr<<"AIO dictionary profile total: "<<sum<<" bytes ("<<shared<<" shared seeds)\n";
  if(sum<best_total){auto previous=best;best=trial;best_total=sum;best_patterns=table.lengths.size();best_shared=shared;if(previous!=base){error_code ec;fs::remove_all(previous,ec);if(ec)cerr<<"AIO deferred private cleanup: "<<ec.message()<<"\n";}}
  else {error_code ec;fs::remove_all(trial,ec);if(ec)cerr<<"AIO deferred private cleanup: "<<ec.message()<<"\n";}
 }
 Options validation=s.opt;validation.dictionary=best/"shared.rngdict";uint64_t final=fs::file_size(validation.dictionary);
 index=0;for(const auto& src:files){
  cerr<<"Progress AIO verifying "<<++index<<"/"<<files.size()<<"\n";
  verify(best/src.seed,src,validation);
  if(fs::file_size(src.input)!=src.size||filehash(src.input)!=src.hash)fail("AIO input changed: "+src.input.u8string());
  auto bytes=fs::file_size(best/src.seed);
  final=plus(final,bytes);
  cerr<<"AIO final seed "<<src.seed.u8string()<<": "<<bytes<<" bytes (";
  if(bytes==src.best)cerr<<src.choice;else {ifstream seed(best/src.seed,ios::binary);auto h=header(seed);cerr<<(h.version==25?"shared Zstd":"shared pattern");}
  if(bytes<=UINT64_MAX/4)cerr<<", "<<3+(bytes*4+2)/3<<" printable characters";
  cerr<<")\n";
 }
 if(final!=best_total)fail("AIO package size changed during verification");
 publish_package(best,dest);
 cerr<<"Progress AIO complete\n";
 if(!best_shared)cerr<<"AIO dictionary not needed: no tested shared package beat the independent seeds. Empty dictionary is "<<empty_blob.size()<<" bytes (not 1 KiB of data).\n";
 cerr<<"AIO selected: "<<best_patterns<<" patterns, "<<best_shared<<" dictionary-dependent seeds\n";
 cerr<<"AIO original "<<original<<" bytes; independent package "<<baseline<<" bytes; selected package "<<best_total<<" bytes; savings "<<baseline-best_total<<" bytes\n";
 cerr<<"AIO final dictionary bytes: "<<fs::file_size(dest/"shared.rngdict")<<"\n";
 cerr<<"AIO output: "<<dest.u8string()<<"\n";
}
} // namespace aio
