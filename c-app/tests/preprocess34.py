"""Run: python tests/preprocess34.py /path/to/rngenc /path/to/rnggen"""
import pathlib, random, subprocess, sys, tempfile
enc, gen = map(lambda p: str(pathlib.Path(p).resolve()), sys.argv[1:3])
with tempfile.TemporaryDirectory() as d:
    p = pathlib.Path(d); source = p/'input.bin'; seed = p/'seed'; restored = p/'restored'
    r = random.Random(5); original = bytes(r.randrange(16) for _ in range(300000)); source.write_bytes(original)
    subprocess.run([enc,str(source),'3','--rng','0.1','--lossy','10','--file',str(seed)],check=True)
    subprocess.run([gen,'--file',str(seed),'--output',str(restored)],check=True)
    data=restored.read_bytes(); assert len(data)==len(original)
    assert sum(a!=b for a,b in zip(data,original))<=30000
    assert data[:4096]==original[:4096] and data[-4096:]==original[-4096:]
    assert subprocess.run([enc,str(source),'1','--file',str(source)]).returncode!=0
    assert subprocess.run([gen,'--file',str(seed),'--output',str(source)]).returncode!=0
    assert source.read_bytes()==original
