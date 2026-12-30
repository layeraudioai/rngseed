"""AIO corpus optimizer tests using synthetic data, no external assets."""
import pathlib, random, subprocess, sys, tempfile, os, re
build=pathlib.Path(sys.argv[1]).resolve()
suffix=".exe" if os.name=="nt" else ""
enc,gen=[build/(n+suffix) for n in ("rngenc","rnggen")]
old=pathlib.Path(sys.argv[2]).resolve()/( "rnggen"+suffix) if len(sys.argv)>2 else gen
previous_enc=pathlib.Path(sys.argv[3]).resolve()/("rngenc"+suffix) if len(sys.argv)>3 else None
def run(*args,ok=True):
    p=subprocess.run(list(map(str,args)),capture_output=True,timeout=300)
    log=p.stderr.decode(errors="replace")
    assert (p.returncode==0)==ok,(args,log[-6000:])
    return p.stdout,log
def aio(dest,files,**kwargs):
    return run(enc,"--aio",dest,"--dict-limit-kib",64,"--level",6,"--memory",512,"--threads",2,"--",*files,**kwargs)
assert run(enc,"--version")[0].strip()=="RNGSeed 4.2.0.66.69.31416\u0305".encode("utf-8")
assert run(gen,"--version")[0].strip()=="RNGSeed 4.2.0.66.69.31416\u0305".encode("utf-8")
with tempfile.TemporaryDirectory() as tmp:
    p=pathlib.Path(tmp);r=random.Random(43)
    motifs=[r.randbytes(2048) for _ in range(12)]
    files=[]
    for i in range(5):
        sub=p/f"source {i}";sub.mkdir()
        f=sub/("same.bin" if i<2 else f"f{i}.bin")
        order=list(range(len(motifs)));r.shuffle(order)
        f.write_bytes(b"".join(r.randbytes(17+i)+motifs[j]+r.randbytes(97+i) for j in order))
        files.append(f)
    # Empty and algorithmic files exercise independent selection.
    for name,data in [("empty.bin",b""),("run.bin",b"\x99"*16384)]:
        f=p/name;f.write_bytes(data);files.append(f)
    before={f:f.read_bytes() for f in files}
    dest=p/"AIO output"
    _,log=aio(dest,files)
    print("\n".join(x for x in log.splitlines() if x.startswith(("AIO learned preference","AIO independent package","AIO dictionary profile total","AIO selected:","AIO original"))))
    m=re.search(r"independent package (\d+) bytes; selected package (\d+) bytes; savings (\d+) bytes",log)
    assert m and int(m[2])<int(m[1]) and int(m[3])==int(m[1])-int(m[2])
    assert "AIO learned preference" in log
    assert "AIO fast search" in log
    assert log.count("Progress AIO test ")<=2*len(files)
    assert log.count("Progress AIO shared test ")<=2*len(files)
    assert log.count("Progress AIO dictionary profile ")<=2
    assert "+chain" not in log and "full@" not in log
    assert "Progress AIO shared test" in log and "Progress AIO test" in log
    seeds=sorted(dest.glob("*.rngseed"));dictfile=dest/"shared.rngdict"
    assert len(seeds)==len(files) and len(list(dest.iterdir()))==len(files)+1
    assert dictfile.stat().st_size<=65536
    assert sum(x.stat().st_size for x in dest.iterdir())==int(m[2])
    assert (dest/"same.bin.rngseed").exists() and (dest/"same.bin (2).rngseed").exists()
    for i,f in enumerate(files):
        name="same.bin (2)" if i==1 else f.name
        seed=dest/(name+".rngseed");out=p/f"restored-{i}"
        run(gen,"--file",seed,"--dictionary",dictfile,"--output",out)
        assert out.read_bytes()==before[f]
        if seed.read_bytes()[3]!=25:run(old,"--verify","--file",seed,"--dictionary",dictfile)
    if previous_enc:
        previous_package=p/"previous"
        run(previous_enc,"--aio",previous_package,"--dict-limit-kib",64,"--level",6,"--memory",512,"--threads",2,"--",*files)
        old_total=sum(x.stat().st_size for x in previous_package.iterdir())
        # Fast mode trades search breadth for time; it need not match the deep search.
        print("Previous 4.2.0.1 package:",old_total,"bytes; new:",m[2],"bytes")
    # Existing destination cannot be overwritten; repeat into a fresh folder.
    previous={x.name:x.read_bytes() for x in dest.iterdir()}
    aio(dest,files,ok=False)
    assert {x.name:x.read_bytes() for x in dest.iterdir()}==previous
    again=p/"again";aio(again,files)
    assert {x.name:x.read_bytes() for x in again.iterdir()}==previous
    missing=p/"missing";aio(missing,[files[0],p/"absent"],ok=False)
    assert not missing.exists()
    unrelated=[]
    for i in range(2):
        f=p/f"random-{i}.bin";f.write_bytes(r.randbytes(4096));unrelated.append(f)
    no_dict=p/"unrelated";_,log2=aio(no_dict,unrelated)
    assert "AIO selected: 0 patterns, 0 dictionary-dependent seeds" in log2
    for f in unrelated:run(gen,"--verify","--file",no_dict/(f.name+".rngseed"))
    assert all(f.read_bytes()==data for f,data in before.items())
    assert not list(p.glob(".rngseed-tmp-*"))
    print("PASS lossless corpus optimization, total size, independent fallback, 4.2 decoder, duplicate names, deterministic repeat, no overwrite, unchanged inputs, temp cleanup")

# Concurrent publication and opt-in deeper search, using a tiny source.
import concurrent.futures
with tempfile.TemporaryDirectory() as tmp:
    p=pathlib.Path(tmp);f=p/"test.bin";f.write_bytes(b"ABC"*2048)
    def make(out,extra=()):
        return subprocess.run([str(enc),"--aio",str(out),"--dict-limit-kib","16","--level","3","--memory","512",*extra,"--",str(f)],capture_output=True,timeout=180)
    with concurrent.futures.ThreadPoolExecutor(2) as pool:
        results=list(pool.map(make,[p/"race",p/"race"]))
    assert sorted(x.returncode for x in results)==[0,1]
    assert len(list((p/"race").iterdir()))==2
    assert b"AIO fast dictionary skipped: all independent seeds" in next(x.stderr for x in results if x.returncode==0)
    deep=make(p/"deep",["--exhaustive"]);assert deep.returncode==0,deep.stderr[-4000:]
    assert b"AIO test test.bin: auto@3+chain" in deep.stderr
    restored=p/"output.bin"
    run(gen,"--file",p/"deep"/"test.bin.rngseed","--dictionary",p/"deep"/"shared.rngdict","--output",restored)
    assert restored.read_bytes()==f.read_bytes()
    assert not list(p.glob(".rngseed-tmp-*"))
    print("PASS concurrent same-output package race, exhaustive chain trial, complete restored file, private stage cleanup")

# Exercise the bounded sampling branch on larger files.
with tempfile.TemporaryDirectory() as tmp:
    p=pathlib.Path(tmp);r=random.Random(31416);common=r.randbytes(9*1024*1024+32768)
    files=[]
    for i in range(2):
        f=p/f"large{i}.bin";f.write_bytes(common+r.randbytes(16384*(i+1)));files.append(f)
    dest=p/"out"
    _,log=run(enc,"--aio",dest,"--level",6,"--dict-limit-kib",16,"--memory",512,"--threads",2,"--",*files)
    assert log.count("Progress dictionary: sampled 8388608 /")==2
    for f in files:
        restored=p/(f.name+".restored")
        run(gen,"--file",dest/(f.name+".rngseed"),"--dictionary",dest/"shared.rngdict","--output",restored)
        assert restored.read_bytes()==f.read_bytes()
    print("PASS bounded 8 MiB per-file dictionary mining on two >9 MiB inputs; full restoration checked")
