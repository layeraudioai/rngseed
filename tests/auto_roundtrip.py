import pathlib,random,subprocess,tempfile,sys
enc,gen=map(lambda x:str(pathlib.Path(x).resolve()),sys.argv[1:3])
with tempfile.TemporaryDirectory() as td:
 p=pathlib.Path(td); f=p/'synthetic.z64'; seed=p/'seed'; out=p/'out'
 r=random.Random(28); data=bytes.fromhex('80371240')+r.randbytes(32768)+bytes(32768)+bytes(range(256))*128
 f.write_bytes(data)
 for flags in ([],['--exhaustive']):
  x=subprocess.run([enc,str(f),'16','--threads','1','--progress','--file',str(seed)]+flags,check=True,capture_output=True)
  subprocess.run([gen,'--file',str(seed),'--output',str(out)],check=True,capture_output=True)
  assert out.read_bytes()==data
  print(flags or ['auto'],len(data),seed.stat().st_size,x.stderr.decode());out.unlink();seed.unlink()
