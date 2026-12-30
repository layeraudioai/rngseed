#define ENCODER
#define main rngseed_program_main
#define wmain rngseed_program_wmain
#include "../rng.cpp"
#undef main
#undef wmain
#include <cassert>
int main(){
 Stage workspace(fs::temp_directory_path());
 auto source=workspace.dir/"synthetic.bin",seed=workspace.dir/"mixed.rngseed",dict=workspace.dir/"shared.rngdict";
 mt19937 rnd(416);pat::trainer::Table table;
 table.pool.resize(256*1024);
 for(char& c:table.pool)c=char(rnd());
 table.lengths.assign(16,16384);
 auto serialized=pat::trainer::serialize(table);aio::save_dict(dict,table,serialized);
 B original(CHUNK+65536);
 for(char& c:original)c=char(rnd());
 copy(table.pool.begin(),table.pool.end(),original.begin()+1000);
 copy(table.pool.begin(),table.pool.end(),original.begin()+CHUNK/2);
 {ofstream out(source,ios::binary);write(out,original.data(),original.size());}
 aio::Source src;src.input=source;src.size=original.size();src.hash=filehash(source);
 aio::Settings settings;settings.level=12;
 assert(aio::shared_zstd_write(src,seed,table.pool,settings));
 Options opt;opt.dictionary=dict;
 auto decode_test=[&](const fs::path& path,const Options& options){
  ifstream in(path,ios::binary);auto h=header(in);assert(h.version==25);
  ostringstream out(ios::binary);restore(in,out,h,options);
  assert(out.str()==string(original.begin(),original.end()));
 };
 decode_test(seed,opt);aio::verify(seed,src,opt);
 bool rejected=false;try{decode_test(seed,Options{});}catch(const exception&){rejected=true;}assert(rejected);
 auto wrong=workspace.dir/"wrong.rngdict";{ofstream out(wrong,ios::binary);out<<"wrong";}
 Options bad;bad.dictionary=wrong;rejected=false;
 try{decode_test(seed,bad);}catch(const exception&){rejected=true;}assert(rejected);
 auto corrupt=workspace.dir/"corrupt.rngseed";fs::copy_file(seed,corrupt);
 {fstream f(corrupt,ios::binary|ios::in|ios::out);f.seekg(-1,ios::end);char c=char(f.get());f.seekp(-1,ios::end);f.put(char(c^1));}
 rejected=false;try{decode_test(corrupt,opt);}catch(const exception&){rejected=true;}assert(rejected);
 cout<<"PASS v25 mixed windows, exact output, missing/wrong dictionary, corrupted checksum\n";
}
