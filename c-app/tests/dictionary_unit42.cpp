#define ENCODER
#define main rngseed_program_main
#define wmain rngseed_program_wmain
#include "../rng.cpp"
#undef main
#undef wmain
#include <cassert>
int main(){
 using namespace pat;
 trainer::Table t;
 t.lengths={8192,8192,8192,8192};
 t.pool.insert(t.pool.end(),8192,'A');
 for(unsigned i=0;i<8192;++i)t.pool.push_back(char(i));
 uint32_t st=0x12345678u;
 for(unsigned i=0;i<8192;i+=4){for(unsigned j=0;j<4;++j)t.pool.push_back(char(st>>(8*j)));st=step(st);}
 t.pool.insert(t.pool.end(),8192,'A');
 auto serialized=trainer::serialize(t);
 assert(serialized.size()<200);
 istringstream in(serialized,ios::binary);char magic[8];read(in,magic,8);assert(memcmp(magic,DICT_MAGIC,8)==0);
 assert(get(in)==t.pool.size()&&get(in)==t.lengths.size());
 for(auto n:t.lengths)assert(get(in)==n);
 assert(get(in)==t.pool.size());
 auto mode=in.get();assert(mode==1||mode==2);
 Stage stage(fs::temp_directory_path());ofstream out(stage.path,ios::binary);write(out,serialized.data(),serialized.size());out.close();
 DictInfo info;auto pool=load_dictionary(stage.path,&info);
 assert(info.structured&&info.lengths==t.lengths&&pool==t.pool);
 cout<<"PASS algebraic dictionary recipes and table reconstruction: "<<pool.size()<<" -> "<<serialized.size()<<" bytes\n";
}
