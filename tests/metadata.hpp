// Conservative PNG text metadata removal. All chunks are CRC checked; unsupported
// or oversized chunks cause the candidate to be abandoned, never the source edited.
static uint32_t be32(const char* p){return (uint32_t(ubyte(p[0]))<<24)|(uint32_t(ubyte(p[1]))<<16)|(uint32_t(ubyte(p[2]))<<8)|ubyte(p[3]);}
static uint64_t strip_png(istream& in,ostream& out,uint64_t total,uint64_t limit){
 char sig[8]; if(total<8||!in.read(sig,8)||string(sig,8)!="\x89PNG\r\n\x1a\n")return 0;
 write(out,sig,8);uint64_t pos=8,removed=0;bool first=true,idat=false;
 while(total-pos>=12){char head[8],check[4];read(in,head,8);uint32_t n=be32(head);string type(head+4,4);if(n>CHUNK||uint64_t(n)+12>total-pos)return 0;
 B data(n);read(in,data.data(),n);read(in,check,4);if(~crc(crc(~0u,head+4,4),data.data(),n)!=be32(check))return 0;
 if(first&&(type!="IHDR"||n!=13))return 0;
 if(!first&&type=="IHDR")return 0;
 first=false;if(type=="IDAT")idat=true;
 uint64_t bytes=uint64_t(n)+12;pos+=bytes;
 bool drop=(type=="tEXt"||type=="zTXt"||type=="iTXt")&&bytes<=limit-removed;
 if(drop)removed+=bytes;else{write(out,head,8);write(out,data.data(),n);write(out,check,4);}
 if(type=="IEND")return n==0&&idat&&pos==total&&in.peek()==EOF?removed:0;
 }return 0;
}
