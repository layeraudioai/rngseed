#define main rngmain
#include "../rng.cpp"
#undef main
int main(int argc,char** argv){if(argc!=2)return 3;ifstream i(argv[1],ios::binary); B b(1048576);read(i,b.data(),b.size());auto t=mp3shuffle(b);if(t.empty()||mp3unshuffle(t,b.size())!=b)return 1; B z(ZSTD_compressBound(t.size()));auto n=ZSTD_compress(z.data(),z.size(),t.data(),t.size(),9);z.resize(n);if(decompress_block(z,12,b.size())!=b)return 2;cout<<b.size()<<" original, "<<n<<" transformed compressed; round trip OK\n";}
