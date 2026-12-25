// Native LZ4 frame chain, streamed with bounded buffers.
#include <lz4frame.h>
void native_restore(istream& in,ostream& out,uint64_t total){
 LZ4F_dctx* raw=nullptr; if(LZ4F_isError(LZ4F_createDecompressionContext(&raw,LZ4F_VERSION)))fail("LZ4 frame context failed");
 unique_ptr<LZ4F_dctx,decltype(&LZ4F_freeDecompressionContext)> ctx(raw,LZ4F_freeDecompressionContext);
 B src(65536),dst(65536);uint64_t done=0;size_t hint=1;
 while(hint){in.read(src.data(),src.size());size_t n=in.gcount(),pos=0;if(!n)fail("Truncated LZ4 frame");while(pos<n){size_t a=n-pos,b=dst.size();hint=LZ4F_decompress(ctx.get(),dst.data(),&b,src.data()+pos,&a,nullptr);if(LZ4F_isError(hint)||(!a&&!b)||b>total-done)fail("Invalid LZ4 frame");pos+=a;done+=b;write(out,dst.data(),b);if(!hint){if(pos!=n)fail("Trailing LZ4 data");break;}}}
 if(done!=total||in.peek()!=EOF)fail("Invalid native chain length");
}
#ifdef ENCODER
void native_pack(const fs::path& from,const fs::path& to,int level){
 ifstream in(from,ios::binary);ofstream out(to,ios::binary);if(!in||!out)fail("Cannot open native stage");
 LZ4F_cctx* raw=nullptr;if(LZ4F_isError(LZ4F_createCompressionContext(&raw,LZ4F_VERSION)))fail("LZ4 frame context failed");
 unique_ptr<LZ4F_cctx,decltype(&LZ4F_freeCompressionContext)> ctx(raw,LZ4F_freeCompressionContext);
 LZ4F_preferences_t p{};p.frameInfo.blockSizeID=LZ4F_max4MB;p.frameInfo.contentChecksumFlag=LZ4F_contentChecksumEnabled;p.frameInfo.contentSize=fs::file_size(from);p.compressionLevel=level>=10?min(12,level):0;
 B src(CHUNK),dst(LZ4F_compressBound(CHUNK,&p)+LZ4F_HEADER_SIZE_MAX);auto emit=[&](size_t n){if(LZ4F_isError(n))fail("LZ4 frame encode failed");write(out,dst.data(),n);};emit(LZ4F_compressBegin(ctx.get(),dst.data(),dst.size(),&p));while(in.read(src.data(),src.size())||in.gcount()){emit(LZ4F_compressUpdate(ctx.get(),dst.data(),dst.size(),src.data(),in.gcount(),nullptr));}if(!in.eof()||in.bad())fail("Native input read failed");emit(LZ4F_compressEnd(ctx.get(),dst.data(),dst.size(),nullptr));out.close();if(!out)fail("Native output write failed");
}
#endif
