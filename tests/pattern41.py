"""CLI tests + controlled benchmarks. Usage: python tests/pattern41.py BUILD [OLD_BUILD]."""
import pathlib, random, subprocess, sys, tempfile, os, struct, time
build=pathlib.Path(sys.argv[1]).resolve()
old=pathlib.Path(sys.argv[2]).resolve() if len(sys.argv)>2 else None
suffix=".exe" if os.name=="nt" else ""
enc,gen=[build/(x+suffix) for x in ("rngenc","rnggen")]
def run(*args,ok=True):
    p=subprocess.run([str(x) for x in args],capture_output=True,timeout=240)
    assert (p.returncode==0)==ok,(args,p.stderr.decode(errors="replace")[-3000:])
    return p.stdout,p.stderr.decode(errors="replace")
assert run(enc,"--version")[0].strip()=="RNGSeed 4.2.0.66.69.31416\u0305".encode("utf-8")
assert run(gen,"--version")[0].strip()=="RNGSeed 4.2.0.66.69.31416\u0305".encode("utf-8")
r=random.Random(41)
def words32(n,mode):
    x=0x12345678; b=bytearray()
    for _ in range(n):
        b+=struct.pack("<I",x)
        if mode=="xor":
            x^=(x<<13)&0xffffffff;x^=x>>17;x^=(x<<5)&0xffffffff
        else:x=(x*1664525+1013904223)&0xffffffff
    return bytes(b)
def mt32(seed,n):
    # Standard MT19937 single-integer initialization, not Python Random's seeding.
    mask=0xffffffff; state=[seed]
    for j in range(1,624):
        x=state[-1];state.append((1812433253*(x^(x>>30))+j)&mask)
    out=bytearray()
    for j in range(n):
        k=j%624
        if k==0:
            for q in range(624):
                x=(state[q]&0x80000000)|(state[(q+1)%624]&0x7fffffff)
                state[q]=state[(q+397)%624]^(x>>1)^(0x9908b0df if x&1 else 0)
        x=state[k];x^=x>>11;x^=(x<<7)&0x9d2c5680;x^=(x<<15)&0xefc60000;x^=x>>18
        out+=struct.pack("<I",x&mask)
    return bytes(out)
def words64(n,mode):
    a,b=5,8; out=bytearray();mask=(1<<64)-1
    for _ in range(n):
        out+=struct.pack(">Q" if mode=="fib" else "<Q",a)
        if mode=="fib": a,b=b,(a+b)&mask
        else: a^=(a<<13)&mask;a^=a>>7;a^=(a<<17)&mask
    return bytes(out)
# Fake packet framing, no audio or protected content. Sparse payloads,
# repeated templates, variable fields, repeated empty regions.
motifs=[r.randbytes(96) for _ in range(48)]
packets=[]
for j in range(6144):
    payload=motifs[j%48]+r.randbytes(20 if j%9 else 55)
    packets.append(b"PKT!"+struct.pack(">H",j%65536)+payload+b"\0"*(512-6-len(payload)))
framed=b"".join(packets)
# MPEG-header-shaped synthetic bytes, not an audio recording or valid audio stream.
frames=[]
for j in range(7500):
    pad=j%2; width=417+pad
    header=bytes([0xff,0xfb,0x90|(pad<<1),j%4])
    payload=motifs[j%48]+r.randbytes(24)+b"\0"*(width-4-120)
    frames.append(header+payload)
fake_mp3=b"TAG"+b"".join(frames)+b"END"
cases=[
    ("fill3m.bin",b"\0"*(3*1024*1024)),
    ("ramp.bin",bytes(range(256))*12288),
    ("quadratic.bin",bytes((j*j+7*j+3)&255 for j in range(262144))),
    ("xor32.bin",words32(131072,"xor")),
    ("lcg32.bin",words32(65536,"lcg")),
    ("xor64.bin",words64(65536,"xor")),
    ("fib64.bin",words64(65536,"fib")),
    ("counter.bin",b"".join(struct.pack(">I",(j*53+12)&0xffffffff) for j in range(65536))),
    ("tile.bin", (b"abcdefghijklmno"*3000+b"\xaa"*2048)*4),
    ("alphabet.bin",bytes(r.choice((1,127,151,255)) for _ in range(32768))),
    ("framed3m.bin",framed),
    ("mpeg-shaped.bin",fake_mp3),
    ("random.bin",r.randbytes(64*1024)),
    ("empty.bin",b""),
]
with tempfile.TemporaryDirectory() as tmp:
    p=pathlib.Path(tmp); seed=p/"out.rngseed"; restored=p/"restored.bin"
    stale=p/".rngseed-tmp-old";stale.mkdir();(stale/"data").write_bytes(b"preserve")
    for name,data in cases:
        source=p/name;source.write_bytes(data)
        _,log=run(enc,source,12,"--codec","patterns","--file",seed)
        assert seed.read_bytes()[:4]==b"RNG\x18"
        run(gen,"--verify","--file",seed)
        run(gen,"--file",seed,"--output",restored)
        assert restored.read_bytes()==data and source.read_bytes()==data
        print("PASS pattern",name,len(data),"->",seed.stat().st_size,log.split("Pattern recipes:")[-1].splitlines()[0],flush=True)
        seed.unlink();restored.unlink()
    source=p/"fill3m.bin"
    printable,log=run(enc,source,12,"--codec","patterns","--short","128")
    s=printable.decode().strip()
    assert s.startswith("RO.") and len(s)<=128
    run(gen,s,"--output",restored);assert restored.read_bytes()==source.read_bytes();restored.unlink()
    print("PASS hand-typed seed",len(s),"characters",flush=True)
    _,log=run(enc,p/"random.bin",12,"--short","128","--file",seed,ok=False)
    assert "No output created" in log and not seed.exists()
    rng=p/"mt3m.bin";rng.write_bytes(mt32(41,3*1024*1024//4))
    printed,log=run(enc,rng,16,"--codec","patterns","--short","128")
    code=printed.decode().strip();assert len(code)<=128 and "Exact seeded RNG schema" in log
    run(gen,code,"--output",restored);assert restored.read_bytes()==rng.read_bytes()
    print("PASS MT19937 3 MiB ->",len(code),"characters",code,flush=True);restored.unlink()
    # Dictionary references to user-supplied files. Missing/wrong dict fails.
    dictionary=p/"reference.bin";reference=p/"reference-source.bin";reference.write_bytes(r.randbytes(512*1024))
    run(enc,"--make-dictionary",dictionary,"--dict-raw",reference,reference)
    dict_len=dictionary.stat().st_size;assert dict_len
    assert dict_len<=reference.stat().st_size
    assert reference.read_bytes()[:32]==dictionary.read_bytes()[:32]
    source=p/"related.bin";source.write_bytes(dictionary.read_bytes()[1234:401234])
    run(enc,source,12,"--codec","patterns","--dictionary",dictionary,"--file",seed)
    size=seed.stat().st_size;assert size<160
    run(gen,"--file",seed,"--output",restored,ok=False);assert not restored.exists()
    run(gen,"--file",seed,"--dictionary",p/"random.bin","--output",restored,ok=False);assert not restored.exists()
    run(gen,"--file",seed,"--dictionary",dictionary,"--output",restored);assert restored.read_bytes()==source.read_bytes()
    print("PASS shared dictionary",len(source.read_bytes()),"->",size,"bytes",flush=True)
    restored.unlink();seed.unlink()
    # Corrupt seed rejected, no original or pre-existing output overwritten.
    run(enc,p/"fill3m.bin",12,"--codec","patterns","--file",seed);bad=bytearray(seed.read_bytes());bad[-1]^=1;seed.write_bytes(bad)
    run(gen,"--file",seed,"--output",restored,ok=False);assert not restored.exists();seed.unlink()
    assert list(p.glob(".rngseed-tmp-*"))==[stale] and (stale/"data").read_bytes()==b"preserve"
    for name in ["fill3m.bin","ramp.bin","xor32.bin","framed3m.bin","mpeg-shaped.bin","random.bin"]:
        source=p/name
        t=time.monotonic();run(enc,source,12,"--no-patterns","--file",seed);baseline=seed.stat().st_size;baseline_t=time.monotonic()-t;seed.unlink()
        if old:
            run(old/("rngenc"+suffix),source,12,"--file",seed);assert seed.stat().st_size==baseline;seed.unlink()
        t=time.monotonic();run(enc,source,12,"--file",seed);new=seed.stat().st_size;elapsed=time.monotonic()-t
        assert new<=baseline;run(gen,"--file",seed,"--output",restored);assert restored.read_bytes()==source.read_bytes()
        print("BENCH",name,source.stat().st_size,baseline,new,round(baseline_t,3),round(elapsed,3),flush=True)
        seed.unlink();restored.unlink()
print("All 4.1 pattern tests passed")
