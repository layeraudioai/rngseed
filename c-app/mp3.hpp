// MPEG Layer III frame-aware reversible permutation. No audio decoding.
size_t mp3frame(const char* p,size_t n){
 if(n<4)return 0;
 unsigned a=ubyte(p[0]),b=ubyte(p[1]),c=ubyte(p[2]);
 unsigned v=(b>>3)&3, rate=(c>>2)&3, br=c>>4;
 if(a!=255||(b&224)!=224||v==1||((b>>1)&3)!=1||rate==3||br==0||br==15)return 0;
 static const unsigned rates[]={44100,48000,32000};
 static const unsigned high[]={0,32,40,48,56,64,80,96,112,128,160,192,224,256,320};
 static const unsigned low[]={0,8,16,24,32,40,48,56,64,80,96,112,128,144,160};
 unsigned hz=rates[rate]/(v==3?1:v==2?2:4);
 return (v==3?144000u*high[br]:72000u*low[br])/hz+((c>>1)&1);
}
B mp3shuffle(const B& src){
 vector<size_t> offsets; size_t p=0,n=src.size();
 while(p+4<=n){size_t f=mp3frame(src.data()+p,n-p);
  if(!f||f>n-p||!mp3frame(src.data()+p+f,n-p-f)){++p;continue;}
  do{offsets.push_back(p);p+=f;f=mp3frame(src.data()+p,n-p);}while(f&&f<=n-p);
 }
 if(offsets.size()<8)return {};
 ostringstream o(ios::binary);put(o,offsets.size());size_t last=0;
 for(auto x:offsets){put(o,x-last);last=x;}
 for(unsigned lane=0;lane<4;++lane)for(auto x:offsets)o.put(src[x+lane]);
 last=0;for(auto x:offsets){write(o,src.data()+last,x-last);last=x+4;}write(o,src.data()+last,n-last);
 auto s=o.str();return B(s.begin(),s.end());
}
B mp3unshuffle(const B& src,size_t n){
 istringstream i(string(src.begin(),src.end()),ios::binary);auto count=get(i);if(n<32||count<8||count>n/4)fail("Invalid MP3 frame count");
 vector<size_t> offsets;offsets.reserve(size_t(count));size_t last=0;
 for(size_t j=0;j<count;++j){auto d=get(i);if(d>n-last||last+d>n-4||(j&&d<4))fail("Invalid MP3 offset");last+=size_t(d);offsets.push_back(last);}
 B out(n);for(unsigned lane=0;lane<4;++lane)for(auto x:offsets)read(i,out.data()+x+lane,1);
 last=0;for(auto x:offsets){read(i,out.data()+last,x-last);last=x+4;}read(i,out.data()+last,n-last);if(i.peek()!=EOF)fail("Extra MP3 data");return out;
}
