import pathlib, subprocess, tempfile, sys, zlib, struct
enc,gen=map(lambda x:str(pathlib.Path(x).resolve()),sys.argv[1:3])
def var(n):
 b=bytearray()
 while n>=128:b.append((n&127)|128);n>>=7
 b.append(n);return bytes(b)
with tempfile.TemporaryDirectory() as td:
 p=pathlib.Path(td); f=p/'input.bin'; seed=p/'seed'; out=p/'out'
 # A long repeating recipe, compressed by the existing Zstd encoder.
 recipe=bytes(range(128))*100; f.write_bytes(recipe)
 subprocess.run([enc,str(f),'6','--codec','zstd','--file',str(seed)],check=True,capture_output=True)
 raw=seed.read_bytes(); j=4
 def get():
  global j
  n=0;s=0
  while True:
   x=raw[j];j+=1;n|=(x&127)<<s;s+=7
   if x<128:return n
 k=get();j+=k;get();get();tag=get();assert tag%16==2
 payload=bytes([6])+raw[j:j+tag//16]; data=recipe*2
 wrapped=b'RNG\x0e'+var(1)+b'x'+var(len(data))+var(len(data))+var(len(payload)*16+15)+payload+struct.pack('<I',zlib.crc32(data))
 seed.write_bytes(wrapped);subprocess.run([gen,'--file',str(seed),'--output',str(out)],check=True,capture_output=True);assert out.read_bytes()==data
 out.unlink();seed.write_bytes(wrapped[:-1]);assert subprocess.run([gen,'--file',str(seed),'--output',str(out)],capture_output=True).returncode!=0;assert not out.exists()
 print('Wrapped recipe decode and truncated seed rejection passed')
