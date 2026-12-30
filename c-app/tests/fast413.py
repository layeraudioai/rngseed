"""Fast direct/manual patterns, dictionary handling, bounded printable output and compatibility."""
from pathlib import Path
import os, random, subprocess, sys, tempfile, time
build=Path(sys.argv[1]).resolve()
old=Path(sys.argv[2]).resolve() if len(sys.argv)>2 else None
suffix=".exe" if os.name=="nt" else ""
enc,gen=(build/(n+suffix) for n in ("rngenc","rnggen"))
def run(*args,ok=True):
    t=time.monotonic()
    p=subprocess.run([str(x) for x in args],capture_output=True,timeout=180)
    log=p.stderr.decode("utf-8","replace")
    assert (p.returncode==0)==ok,(args,log)
    return p.stdout,log,time.monotonic()-t
assert run(enc,"--version")[0].strip()=="RNGSeed 4.2.0.66.69.31416\u0305".encode("utf-8")
assert run(gen,"--version")[0].strip()=="RNGSeed 4.2.0.66.69.31416\u0305".encode("utf-8")
with tempfile.TemporaryDirectory() as d:
    p=Path(d);r=random.Random(413)
    dictionary=p/"large corpus.rngdict";corpus=r.randbytes(24*1024*1024);dictionary.write_bytes(corpus)
    src=p/"reference.bin";data=corpus[54321:54321+3*1024*1024];src.write_bytes(data)
    seed=p/"seed.rngseed";output=p/"restore.bin"
    for codec,extra in [("patterns-fast",[]),("lz4",[]),("zstd",[])]:
        stdout,log,t=run(enc,src,12,"--codec",codec,"--dictionary",dictionary,"--file",seed,"--short",200,"--print-seed",*extra)
        text=stdout.decode().strip()
        assert text.startswith("RO.") and len(text)<=200 and len(text)==3+(seed.stat().st_size*4+2)//3
        assert "Fast pattern path" in log and "Shared dictionary references used" in log
        assert "Self-contained pattern candidate" not in log
        assert seed.stat().st_size<150
        run(gen,text,"--dictionary",dictionary,"--output",output)
        assert output.read_bytes()==data
        output.unlink()
        if old:
            run(old/("rnggen"+suffix),"--file",seed,"--dictionary",dictionary,"--output",output)
            assert output.read_bytes()==data;output.unlink()
        run(gen,"--verify","--file",seed,ok=False)
        invalid=p/"wrong.rngdict";invalid.write_bytes(b"wrong")
        run(gen,"--verify","--file",seed,"--dictionary",invalid,ok=False)
        print("PASS",codec,"3 MiB ->",seed.stat().st_size,"bytes,",len(text),"characters,",round(t,3),"s",flush=True)
        seed.unlink()
    # An unrelated dictionary must not be required when no refs are emitted.
    independent=p/"zeros.bin";independent.write_bytes(b"\0"*(3*1024*1024))
    _,log,_=run(enc,independent,20,"--codec","patterns-fast","--dictionary",dictionary,"--file",seed)
    assert "No dictionary references; emitted self-contained seed" in log
    run(gen,"--file",seed,"--output",output);assert output.read_bytes()==independent.read_bytes()
    output.unlink();seed.unlink()
    # Direct mode with no dictionary and manual + optional pattern search.
    for codec,extra in [("patterns-fast",[]),("lz4",["--fast-patterns"])]:
        run(enc,independent,12,"--codec",codec,"--file",seed,*extra)
        run(gen,"--file",seed,"--output",output);assert output.read_bytes()==independent.read_bytes()
        output.unlink();seed.unlink()
    random_file=p/"random.bin";random_file.write_bytes(r.randbytes(1024*1024))
    stdout,log,_=run(enc,random_file,12,"--codec","patterns-fast","--short",128,"--file",seed,"--print-seed",ok=False)
    assert not seed.exists() and not stdout and "No output created" in log
    for args in (["--print-seed"],["--codec","patterns-fast","--minify","reversible"],["--codec","patterns-fast","--memory",64],["--codec","lz4","--dictionary",dictionary,"--no-patterns"]):
        run(enc,random_file,12,"--file",seed,*args,ok=False);assert not seed.exists()
    # Fresh existing output protected.
    seed.write_bytes(b"preserve");run(enc,src,12,"--codec","patterns-fast","--file",seed,ok=False);assert seed.read_bytes()==b"preserve";seed.unlink()
    print("PASS absent/incorrect dictionary, independent fast seed, manual opt-in, bounded print, invalid combinations, old decoder compatibility, no overwrite",flush=True)
    # Measure comparable codec settings on mixed repeated/random binary data.
    sample=p/"mixed.bin";sample.write_bytes(r.randbytes(512*1024)*3+r.randbytes(512*1024))
    for codec in ("patterns-fast","patterns","auto"):
        _,log,t=run(enc,sample,12,"--codec",codec,"--file",seed)
        run(gen,"--file",seed,"--output",output);assert output.read_bytes()==sample.read_bytes()
        print("BENCH",codec,sample.stat().st_size,"->",seed.stat().st_size,"bytes",round(t,3),"s",flush=True)
        seed.unlink();output.unlink()
    assert src.read_bytes()==data and dictionary.read_bytes()==corpus
    assert not list(p.rglob(".rngseed-tmp-*"))
    print("All fast mode tests passed",flush=True)
