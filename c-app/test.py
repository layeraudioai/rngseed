import pathlib, tempfile, subprocess, sys, os
b=pathlib.Path(sys.argv[1]).resolve(); enc=b/('rngenc.exe' if os.name=='nt' else 'rngenc'); gen=b/('rnggen.exe' if os.name=='nt' else 'rnggen')
def run(*args,ok=True):
 r=subprocess.run([str(a) for a in args],capture_output=True); assert (r.returncode==0)==ok,r.stderr; return r.stdout.strip()
with tempfile.TemporaryDirectory() as d:
 p=pathlib.Path(d); f=p/'é.n64'; seed=p/'a.rngseed'; out=p/'out'; count=0
 for data in [b'',b'abc'*10000,os.urandom(10000),b'abcd'*1100000+os.urandom(10000)]:
  f.write_bytes(data); sizes={}
  for codec in ['raw','lz4','zstd','lzma2','auto']:
   run(enc,f,12,'--file',seed,'--codec',codec); sizes[codec]=seed.stat().st_size; run(gen,'--file',seed,'--output',out); assert out.read_bytes()==data; out.unlink(); seed.write_bytes(seed.read_bytes()[:-1]); run(gen,'--file',seed,'--output',out,ok=False); assert not out.exists(); seed.unlink(); count+=2
  assert sizes['auto']<=min(sizes.values()); print(len(data),sizes)
 f.write_bytes(b'abc'*100); s=run(enc,f,12); run(gen,s.decode(),'--output',out); assert out.read_bytes()==f.read_bytes(); count+=1
 print(count,'checks passed')
with tempfile.TemporaryDirectory() as d:
 p=pathlib.Path(d); f=p/'data.bin'; seed=p/'data.rngseed'; out=p/'out'
 x=123456789; prng=bytearray()
 for _ in range(250000):
  prng.extend(x.to_bytes(4,'little')); x^=(x<<13)&0xffffffff; x^=x>>17; x^=(x<<5)&0xffffffff
 for kind,data in [(4,b'\xff'*1000000),(5,bytes(range(256))*3906),(6,b'hello'*200000),(7,bytes(prng)),(7,bytes(prng[:-1]))]:
  f.write_bytes(data); run(enc,f,12,'--file',seed,'--codec','procedural'); raw=seed.read_bytes(); assert raw[:4]==b'RNG\x0e'; j=4
  def var():
   global j
   v=0; shift=0
   while True:
    c=raw[j]; j+=1; v|=(c&127)<<shift; shift+=7
    if c<128:return v
  k=var(); j+=k; assert var()==len(data); assert var()==len(data); assert var()%16==kind
  run(gen,'--file',seed,'--output',out); assert out.read_bytes()==data; print('procedural',kind,len(data),len(raw)); out.unlink(); seed.unlink()
 print('5 procedural round trips passed')
with tempfile.TemporaryDirectory() as d:
 p=pathlib.Path(d); f=p/'mixed.bin'; seed=p/'mixed.rngseed'; out=p/'out'
 mask=(1<<64)-1
 def mix(x):
  x=((x^(x>>30))*0xbf58476d1ce4e5b9)&mask; x=((x^(x>>27))*0x94d049bb133111eb)&mask; return x^(x>>31)
 for mode in range(3,7):
  x=123456789; data=bytearray()
  for j in range(10000):
   data.extend((mix(x) if mode==6 else x).to_bytes(4 if mode<=4 else 8,'little'))
   if mode==3: x^=(x<<13)&0xffffffff; x^=x>>17; x^=(x<<5)&0xffffffff
   elif mode==4: x=(x*1664525+1013904223)&0xffffffff
   elif mode==5: x^=(x<<13)&mask; x^=x>>7; x^=(x<<17)&mask
   else: x=(x+0x9e3779b97f4a7c15)&mask
  data[500]^=42; data[5000]^=17; data=os.urandom(137)+data+os.urandom(93)
  f.write_bytes(data); run(enc,f,12,'--file',seed,'--codec','hybrid'); assert seed.stat().st_size<500; run(gen,'--file',seed,'--output',out); assert out.read_bytes()==data; print('hybrid',mode,len(data),seed.stat().st_size); out.unlink(); seed.unlink()
with tempfile.TemporaryDirectory() as d:
 p=pathlib.Path(d); f=p/'parallel.bin'; f.write_bytes((b'abcde'*900000)+os.urandom(4300000)+b'Z'*4200000); seeds=[]
 for codec in ['auto','lz4','hybrid','raw']:
  seeds=[]
  for threads in [1,2,4]:
   seed=p/f'{codec}-{threads}.rngseed'; out=p/'out'; run(enc,f,3,'--codec',codec,'--threads',threads,'--memory',2048,'--progress','--file',seed); seeds.append(seed.read_bytes()); run(gen,'--file',seed,'--threads',threads,'--output',out); assert out.read_bytes()==f.read_bytes(); out.unlink()
  assert seeds[0]==seeds[1]==seeds[2]
 run(enc,f,12,'--memory',1,'--file',p/'bad',ok=False); assert not (p/'bad').exists()
 print('12 parallel round trips, 4 deterministic comparisons, 1 budget rejection passed')
with tempfile.TemporaryDirectory() as d:
 p=pathlib.Path(d); f=p/'advanced.bin'; out=p/'out'; seed=p/'new.rngseed'
 q=bytes((j*(j-1)//2*3+j*7+19)%256 for j in range(100000))
 for data in [os.urandom(137)+b'patternXYZ'*10000+os.urandom(93),os.urandom(137)+q+os.urandom(93)]:
  f.write_bytes(data); run(enc,f,12,'--codec','hybrid','--file',seed); assert seed.stat().st_size<400; run(gen,'--file',seed,'--output',out); assert out.read_bytes()==data; print('advanced',len(data),seed.stat().st_size); seed.unlink(); out.unlink()
with tempfile.TemporaryDirectory() as d:
 p=pathlib.Path(d); f=p/'repeat.bin'; seed=p/'repeat.rngseed'; out=p/'out'; block=os.urandom(4*1024*1024); f.write_bytes(block*3)
 run(enc,f,1,'--threads', '2','--file',seed); assert seed.stat().st_size < len(block)+100
 run(gen,'--file',seed,'--output',out); assert out.read_bytes()==f.read_bytes()
 print('Deduplication:',f.stat().st_size,seed.stat().st_size)
 raw=seed.read_bytes(); seed.unlink(); out.unlink(); run(enc,f,1,'--threads','1','--file',seed); assert seed.read_bytes()==raw
 print('Deduplication determinism passed')
with tempfile.TemporaryDirectory() as d:
 p=pathlib.Path(d); f=p/'shift.bin'; seed=p/'shift.rngseed'; out=p/'out'; block=os.urandom(4*1024*1024); data=block+b'offset!'+block[:-7]; f.write_bytes(data)
 run(enc,f,6,'--threads','2','--file',seed); assert seed.stat().st_size<len(block)+200
 run(gen,'--file',seed,'--output',out); assert out.read_bytes()==data
 print('Shifted partial deduplication:',len(data),seed.stat().st_size)
with tempfile.TemporaryDirectory() as d:
 p=pathlib.Path(d); f=p/'words.bin'; seed=p/'words.rngseed'; out=p/'out'; data=b''.join(((123456789+j*987654321)&0xffffffff).to_bytes(4,'little') for j in range(25000)); f.write_bytes(data)
 run(enc,f,12,'--codec','hybrid','--file',seed); assert seed.stat().st_size<100
 run(gen,'--file',seed,'--output',out); assert out.read_bytes()==data
 print('32-bit additive sequence:',len(data),seed.stat().st_size)
with tempfile.TemporaryDirectory() as d:
 p=pathlib.Path(d); f=p/'sample.bin'; seed=p/'sample.rngseed'; f.write_bytes(b'hello'*1000)
 run(enc,f,12,'--file',seed)
 assert b'RNG v14' in run(gen,'--inspect','--file',seed)
 assert b'5000' in run(gen,'--inspect','--file',seed)
 assert b'verified' in run(gen,'--verify','--file',seed)
 run(gen,'--file',seed,'--output',f,ok=False); assert f.read_bytes()==b'hello'*1000
 seed.write_bytes(seed.read_bytes()[:-1]); run(gen,'--verify','--file',seed,ok=False)
 print('4 inspection, verification, corruption and overwrite checks passed')
