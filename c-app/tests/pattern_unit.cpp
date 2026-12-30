// Exercises actual implementation without invoking CLI parsing.
#define ENCODER
#define main rngseed_program_main
#define wmain rngseed_program_wmain
#include "../rng.cpp"
#undef main
#undef wmain
#include <cassert>
int main(){
 using namespace pat;
 auto rec=[](unsigned op,size_t n,string p){string s;record(s,n,op,p);return s;};
 string s=rec(FILL,64,"A")+rec(RAMP,256,string{char(0),char(1)});
 string def;appendv(def,8);def+="PATTERN!";
 s+=rec(DEFINE,80,def);string ref;appendv(ref,0);s+=rec(REFERENCE,80,ref);
 auto b=expand(s,480,{});assert(b.size()==480&&string(b.data()+320,80)==string(b.data()+400,80));
 string back;appendv(back,8);s+=rec(BACKREF,80,back);
 assert(expand(s,560,{}).size()==560);
 // Schema transposition of synthetic MPEG-header-shaped bytes (no audio).
 B framed={'T','A','G'};
 for(unsigned j=0;j<22;++j){size_t n=417+j%2;B frame(n,char(j));frame[0]=char(0xff);frame[1]=char(0xfb);frame[2]=char(0x90|((j%2)<<1));frame[3]=char(j%4);framed.insert(framed.end(),frame.begin(),frame.end());}
 auto f=frame(framed);assert(!f.empty()&&unframe(f,framed.size())==framed);
 B data(80000);for(size_t j=0;j<data.size();++j)data[j]=char(j*53+j/123);
 for(unsigned stride:{2,4,17,417,512})for(bool delta:{false,true})assert(transform(transform(data,stride,delta,false),stride,delta,true)==data);
 B rng(262144);mt19937 engine(41);for(size_t j=0;j<rng.size();j+=4){auto x=engine();for(unsigned k=0;k<4;++k)rng[j+k]=char(x>>(k*8));}
 auto recipe=script(rng,16,{},{});assert(recipe.bytes.size()<16&&expand(recipe.bytes,rng.size(),{})==rng);
 bool caught=false;try{expand(rec(BACKREF,5,back),5,{});}catch(const exception&){caught=true;}assert(caught);
 caught=false;try{expand(rec(REFERENCE,8,ref),8,{});}catch(const exception&){caught=true;}assert(caught);
 caught=false;try{expand(rec(EXTERNAL,8,ref),8,{});}catch(const exception&){caught=true;}assert(caught);
 cout<<"PASS pattern IDs, history, MPEG frame permutation, stride inversion and malformed references\n";
}
