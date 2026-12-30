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
// Native Zstandard and XZ streams. Fixed I/O buffers; bounded decoder memory.
struct XzState { lzma_stream s=LZMA_STREAM_INIT; ~XzState(){lzma_end(&s);} };
void stream_restore(istream& in,ostream& out,uint64_t total,bool zstd){
 B src(65536),dst(65536);uint64_t done=0;
 auto emit=[&](size_t n){if(n>total-done)fail("Native stream exceeds original size");write(out,dst.data(),n);done+=n;};
 if(zstd){
  unique_ptr<ZSTD_DCtx,decltype(&ZSTD_freeDCtx)> ctx(ZSTD_createDCtx(),ZSTD_freeDCtx);
  if(!ctx||ZSTD_isError(ZSTD_DCtx_setParameter(ctx.get(),ZSTD_d_windowLogMax,27)))fail("Zstd decoder init failed");
  size_t hint=1;while(hint){in.read(src.data(),src.size());size_t n=in.gcount();if(!n)fail("Truncated Zstd stream");ZSTD_inBuffer a{src.data(),n,0};do{ZSTD_outBuffer b{dst.data(),dst.size(),0};size_t old=a.pos;hint=ZSTD_decompressStream(ctx.get(),&b,&a);if(ZSTD_isError(hint)||(old==a.pos&&!b.pos))fail("Invalid Zstd stream");emit(b.pos);if(!hint){if(a.pos!=a.size)fail("Trailing Zstd data");break;}}while(a.pos<a.size);}
 }else{
  XzState x;if(lzma_stream_decoder(&x.s,128ULL<<20,0)!=LZMA_OK)fail("XZ decoder init failed");
  for(;;){if(!x.s.avail_in){in.read(src.data(),src.size());x.s.next_in=reinterpret_cast<const uint8_t*>(src.data());x.s.avail_in=in.gcount();}x.s.next_out=reinterpret_cast<uint8_t*>(dst.data());x.s.avail_out=dst.size();auto r=lzma_code(&x.s,in.eof()?LZMA_FINISH:LZMA_RUN);emit(dst.size()-x.s.avail_out);if(r==LZMA_STREAM_END){if(x.s.avail_in)fail("Trailing XZ data");break;}if(r!=LZMA_OK)fail("Invalid or truncated XZ stream");}
 }
 if(done!=total||in.peek()!=EOF||in.bad())fail("Invalid native stream length");
}
#ifdef ENCODER
void stream_pack(const fs::path& from,const fs::path& to,int level,bool zstd,uint64_t memory){
 ifstream in(from,ios::binary);ofstream out(to,ios::binary);if(!in||!out)fail("Cannot open native stream stage");B src(65536),dst(65536);
 if(zstd){unique_ptr<ZSTD_CCtx,decltype(&ZSTD_freeCCtx)> ctx(ZSTD_createCCtx(),ZSTD_freeCCtx);if(!ctx)fail("Zstd encoder init failed");auto check=[](size_t r){if(ZSTD_isError(r))fail("Native Zstd encode failed");};check(ZSTD_CCtx_setParameter(ctx.get(),ZSTD_c_compressionLevel,min(19,max(1,level))));check(ZSTD_CCtx_setParameter(ctx.get(),ZSTD_c_windowLog,23));check(ZSTD_CCtx_setParameter(ctx.get(),ZSTD_c_checksumFlag,1));check(ZSTD_CCtx_setPledgedSrcSize(ctx.get(),fs::file_size(from)));for(;;){in.read(src.data(),src.size());ZSTD_inBuffer a{src.data(),size_t(in.gcount()),0};bool end=in.eof();if(in.bad()||(!in&&!end))fail("Native input read failed");size_t r;do{ZSTD_outBuffer b{dst.data(),dst.size(),0};r=ZSTD_compressStream2(ctx.get(),&b,&a,end?ZSTD_e_end:ZSTD_e_continue);check(r);write(out,dst.data(),b.pos);}while(a.pos<a.size||(end&&r));if(end)break;}}
 else{XzState x;uint32_t preset=min(6,level/3);while(preset&&lzma_easy_encoder_memusage(preset)>(memory<<20))--preset;if(lzma_easy_encoder_memusage(preset)>(memory<<20)||lzma_easy_encoder(&x.s,preset,LZMA_CHECK_CRC64)!=LZMA_OK)fail("XZ encoder memory/init failed");for(;;){if(!x.s.avail_in){in.read(src.data(),src.size());if(in.bad()||(!in&&!in.eof()))fail("Native input read failed");x.s.next_in=reinterpret_cast<const uint8_t*>(src.data());x.s.avail_in=in.gcount();}x.s.next_out=reinterpret_cast<uint8_t*>(dst.data());x.s.avail_out=dst.size();auto r=lzma_code(&x.s,in.eof()?LZMA_FINISH:LZMA_RUN);write(out,dst.data(),dst.size()-x.s.avail_out);if(r==LZMA_STREAM_END)break;if(r!=LZMA_OK)fail("Native XZ encode failed");}}
 out.close();if(!out)fail("Native stream write failed");
}
#endif
