"""Regression for private stage replacement; run against Windows or Linux build."""
import pathlib, tempfile, subprocess, sys, os, random
b=pathlib.Path(sys.argv[1]).resolve()
enc=b/('rngenc.exe' if os.name=='nt' else 'rngenc')
gen=b/('rnggen.exe' if os.name=='nt' else 'rnggen')
def run(*args, ok=True):
    r=subprocess.run([str(a) for a in args],capture_output=True)
    assert (r.returncode==0)==ok, r.stderr.decode(errors='replace')
    return r.stdout
with tempfile.TemporaryDirectory() as d:
    p=pathlib.Path(d); f=p/'scratch.mid'; seed=p/'scratch.rngseed'; out=p/'restored.mid'
    data=random.Random(401).randbytes(208000)*19+b'abc'*46346
    f.write_bytes(data)
    for opts in [[],[],['--ultimate','--depth','3'],['--native-lz4'],['--rng','0.1'],['--minify','reversible']]:
        if opts: data=data[:208000]*2; f.write_bytes(data)
        run(enc,f,12,'--threads',4,'--memory',1024,'--file',seed,*opts)
        assert seed.read_bytes()[:4]==b'RNG\x17'
        run(gen,'--verify','--file',seed)
        run(gen,'--file',seed,'--output',out)
        assert out.read_bytes()==data and f.read_bytes()==data
        old=seed.read_bytes()
        run(enc,f,0,'--file',seed,ok=False); assert seed.read_bytes()==old
        run(gen,'--file',seed,'--output',f,ok=False); assert f.read_bytes()==data
        out.unlink(); seed.unlink()
        assert not list(p.glob('.rngseed-tmp-*'))
        print('PASS',opts,flush=True)
    run(enc,f,0,'--file',f,ok=False); assert f.read_bytes()==data
    assert not list(p.glob('.rngseed-tmp-*'))
print('All staging checks passed')
