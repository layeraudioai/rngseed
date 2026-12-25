// Integer-only adaptive bit context mixer, format v12 codec 14.
struct ContextModel {
 array<uint16_t,256> a{}; vector<uint16_t> b,c; unsigned prev=0,older=0,node=1;
 ContextModel():b(65536,2048),c(262144,2048){a.fill(2048);}
 unsigned index() const{return ((older*257u+prev)*256u+node)&262143u;}
 unsigned probability() const{return (a[node]+2u*b[prev*256+node]+c[index()])/4;}
 void update(unsigned bit){auto adapt=[bit](uint16_t& p){int v=p;v+=bit?((4095-v+31)/32):-((v-1+31)/32);p=uint16_t(v);};adapt(a[node]);adapt(b[prev*256+node]);adapt(c[index()]);node=node*2+bit;if(node>=256){older=prev;prev=node-256;node=1;}}
};
B context_encode(const B& src){ContextModel m; B out; uint32_t lo=0,hi=~0u; unsigned pending=0,used=0,byte=0;
 auto emit=[&](unsigned bit){byte=(byte<<1)|bit;if(++used==8){out.push_back(char(byte));used=byte=0;}};
 auto flush=[&](unsigned bit){emit(bit);while(pending){emit(bit^1);--pending;}};
 for(char ch:src)for(int k=7;k>=0;--k){unsigned bit=(ubyte(ch)>>k)&1;uint32_t mid=lo+uint32_t(((uint64_t(hi)-lo+1)*(4096-m.probability())>>12)-1);if(bit)lo=mid+1;else hi=mid;m.update(bit);
 for(;;){if(hi<0x80000000u)flush(0);else if(lo>=0x80000000u){flush(1);lo-=0x80000000u;hi-=0x80000000u;}else if(lo>=0x40000000u&&hi<0xc0000000u){++pending;lo-=0x40000000u;hi-=0x40000000u;}else break;lo<<=1;hi=(hi<<1)|1;}}
 ++pending;flush(lo>=0x40000000u);if(used)out.push_back(char(byte<<(8-used)));return out;
}
B context_decode(const B& src,size_t n){ContextModel m;B out(n);size_t pos=0;auto next=[&](){if(pos>=src.size()*8+32)fail("Truncated context stream");size_t j=pos++;return j<src.size()*8?(ubyte(src[j/8])>>(7-j%8))&1u:0u;};uint32_t lo=0,hi=~0u,value=0;for(int j=0;j<32;++j)value=(value<<1)|next();
 for(char& ch:out){unsigned byte=0;for(int k=0;k<8;++k){uint32_t mid=lo+uint32_t(((uint64_t(hi)-lo+1)*(4096-m.probability())>>12)-1);unsigned bit=value>mid;if(bit)lo=mid+1;else hi=mid;m.update(bit);byte=(byte<<1)|bit;
 for(;;){uint32_t offset=0;if(hi<0x80000000u){}else if(lo>=0x80000000u)offset=0x80000000u;else if(lo>=0x40000000u&&hi<0xc0000000u)offset=0x40000000u;else break;lo=(lo-offset)<<1;hi=((hi-offset)<<1)|1;value=((value-offset)<<1)|next();}}ch=char(byte);}return out;}
