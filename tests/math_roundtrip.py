import pathlib, subprocess, tempfile, sys
enc,gen=map(lambda x:str(pathlib.Path(x).resolve()),sys.argv[1:3]); mask=(1<<64)-1
with tempfile.TemporaryDirectory() as td:
 p=pathlib.Path(td); f=p/'math.bin'; seed=p/'math.seed'; out=p/'out.bin'
 for mode in range(4):
  for endian in ('little','big'):
   a,b,c=123456789123456789,987654321987654321,123456789; data=bytearray()
   for j in range(10000):
    data+=a.to_bytes(8,endian)
    if mode==0:a,b=b,(a+b)&mask
    elif mode==1:a,b=(a+b)&mask,(b+c)&mask
    elif mode==2:a^=b
    else:a=(a*6364136223846793005+1442695040888963407)&mask
   f.write_bytes(data); subprocess.run([enc,str(f),'12','--codec','hybrid','--file',str(seed)],check=True,capture_output=True); subprocess.run([gen,'--file',str(seed),'--output',str(out)],check=True,capture_output=True); assert out.read_bytes()==data; assert seed.stat().st_size<100; print(mode,endian,len(data),seed.stat().st_size); seed.unlink();out.unlink()
