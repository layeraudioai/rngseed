"""Compact dictionary training, reference utility, backwards compatibility."""
import pathlib, random, subprocess, sys, tempfile, os, re, hashlib
build=pathlib.Path(sys.argv[1]).resolve()
suffix=".exe" if os.name=="nt" else ""
enc,gen=[build/(n+suffix) for n in ("rngenc","rnggen")]
def run(*args,ok=True):
    p=subprocess.run([str(a) for a in args],capture_output=True,timeout=180)
    msg=p.stderr.decode(errors="replace")
    assert (p.returncode==0)==ok,(args,msg)
    return p.stdout,msg
assert run(enc,"--version")[0].strip()=="RNGSeed 4.2.0.66.69.31416\u0305".encode("utf-8")
assert run(gen,"--version")[0].strip()=="RNGSeed 4.2.0.66.69.31416\u0305".encode("utf-8")
with tempfile.TemporaryDirectory() as tmp:
    p=pathlib.Path(tmp);r=random.Random(42)
    # Synthetic recurring byte motifs, not music or other protected content.
    motifs=[r.randbytes(2048) for _ in range(14)]
    train=[]
    for f in range(5):
        src=p/f"train {f}.bin"
        order=list(range(len(motifs)));r.shuffle(order)
        src.write_bytes(b"".join(r.randbytes(31+f)+motifs[j]+r.randbytes(613+f) for j in order))
        train.append(src)
    held=p/"held.bin";held.write_bytes(b"".join(r.randbytes(23)+m for m in motifs))
    smart=p/"smart.rngdict";raw=p/"raw.rngdict";same=p/"repeat.rngdict"
    seed=p/"out.rngseed";restored=p/"restored.bin";baseline=p/"baseline.rngseed"
    _,log=run(enc,"--make-dictionary",smart,"--dict-limit-kib",32,*train)
    print(log.strip().splitlines()[-2],flush=True)
    assert smart.read_bytes().startswith(b"RNGDCT2\0") and smart.stat().st_size<=32*1024
    info=run(gen,"--inspect-dictionary",smart)[0].decode();print(info.splitlines()[:5],flush=True)
    count=int(re.search(r"Pattern entries: (\d+)",info)[1]);assert count>0
    listing=run(gen,"--inspect-dictionary",smart,"--all-patterns")[0].decode()
    assert len(re.findall(r"^Pattern \d+:",listing,re.M))==count
    run(enc,"--make-dictionary",same,"--dict-limit-kib",32,*train)
    assert smart.read_bytes()==same.read_bytes()
    run(enc,"--make-dictionary",raw,"--dict-raw",*train)
    assert not raw.read_bytes().startswith(b"RNGDCT2\0")
    originals={f:f.read_bytes() for f in train+[held]}
    run(enc,held,12,"--codec","patterns-fast","--file",baseline)
    _,log=run(enc,held,12,"--codec","patterns-fast","--dictionary",smart,"--file",seed)
    assert "Checking independent fast seed" in log
    assert seed.stat().st_size<baseline.stat().st_size
    run(gen,"--file",seed,"--dictionary",smart,"--output",restored)
    assert restored.read_bytes()==held.read_bytes();restored.unlink()
    run(gen,"--verify","--file",seed,ok=False)
    bad=p/"bad.rngdict";b=bytearray(smart.read_bytes());b[-1]^=1;bad.write_bytes(b)
    run(gen,"--verify","--file",seed,"--dictionary",bad,ok=False)
    run(gen,"--inspect-dictionary",bad,ok=False)
    for b in (smart.read_bytes()[:12],smart.read_bytes()[:-1],b"RNGDCT2\0\xff"*20):
        bad.write_bytes(b);run(gen,"--inspect-dictionary",bad,ok=False)
    print("Held-out file",held.stat().st_size,"independent seed",baseline.stat().st_size,"smart-assisted seed",seed.stat().st_size,flush=True)
    sizes=[]
    for source in train:
        out=p/(source.stem+".rngseed")
        run(enc,source,12,"--codec","patterns-fast","--dictionary",smart,"--file",out)
        run(gen,"--verify","--file",out,"--dictionary",smart)
        sizes.append(out.stat().st_size)
    print("Total training originals",sum(x.stat().st_size for x in train),"legacy raw dictionary",raw.stat().st_size,"smart dictionary",smart.stat().st_size,"training seeds",sum(sizes),"smart total",smart.stat().st_size+sum(sizes),flush=True)
    assert smart.stat().st_size+sum(sizes)<raw.stat().st_size
    # Unrelated predictable input should not become dictionary-dependent.
    zero=p/"zero.bin";zero.write_bytes(b"\0"*65536)
    run(enc,zero,12,"--codec","patterns-fast","--dictionary",smart,"--file",p/"zero.rngseed")
    run(gen,"--verify","--file",p/"zero.rngseed")
    # An empty shared pattern set is legal and does not reproduce unobserved bytes.
    unrelated=p/"unique.bin";unrelated.write_bytes(r.randbytes(4096))
    empty=p/"empty.rngdict";run(enc,"--make-dictionary",empty,"--dict-limit-kib",32,unrelated)
    print(run(gen,"--inspect-dictionary",empty)[0].decode().splitlines()[:5],flush=True)
    # A reference to a tiny shared pattern can cost more after the 32-byte
    # dictionary digest. The complete candidate comparison must reject it.
    short_pattern=b"0123456789abcdef"
    tiny=p/"tiny.rngdict"
    # Raw-window RNGDCT2 fixture: canonical table values, then payload, then SHA.
    meta=bytes([16,1,16]);tiny.write_bytes(b"RNGDCT2\0"+meta+bytes([16,0,16])+short_pattern+hashlib.sha256(meta+short_pattern).digest())
    short_input=p/"small.bin";short_input.write_bytes(short_pattern)
    smallseed=p/"small.rngseed"
    _,tinylog=run(enc,short_input,12,"--codec","patterns-fast","--dictionary",tiny,"--file",smallseed)
    assert "Checking independent fast seed" in tinylog
    run(gen,"--verify","--file",smallseed)
    # Existing output and inputs protected.
    old=smart.read_bytes();run(enc,"--make-dictionary",smart,*train,ok=False);assert smart.read_bytes()==old
    for source,data in originals.items():assert source.read_bytes()==data
    assert not list(p.glob(".rngseed-tmp-*"))
    print("PASS deterministic training, size budget, held-out reuse, full-seed comparison, dictionary integrity, legacy raw, no overwrite",flush=True)
