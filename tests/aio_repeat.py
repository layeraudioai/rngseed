"""AIO regression: use a real bounded shared table when it reduces total bytes.
No third-party samples required. Run with NEW_BUILD [OLD_BUILD].
"""
import pathlib, random, sys, tempfile, subprocess, os, re
suffix=".exe" if os.name=="nt" else ""
build=pathlib.Path(sys.argv[1]).resolve()
enc,gen=(build/(n+suffix) for n in ("rngenc","rnggen"))
old=pathlib.Path(sys.argv[2]).resolve() / ("rnggen"+suffix) if len(sys.argv)>2 else None
def run(*args,ok=True):
    p=subprocess.run(list(map(str,args)),capture_output=True,timeout=300)
    assert (p.returncode==0)==ok,(args,p.stderr[-4000:])
    return p.stdout.decode("utf-8",errors="replace"),p.stderr.decode("utf-8",errors="replace")
def package(dest,files,*flags):
    return run(enc,"--aio",dest,"--dict-limit-kib",256,"--level",12,"--threads",2,"--memory",512,*flags,"--",*files)
with tempfile.TemporaryDirectory() as tmp:
    p=pathlib.Path(tmp);r=random.Random(651416)
    motifs=[r.randbytes(8192) for _ in range(20)]
    files=[]
    for k in range(4):
        order=list(range(len(motifs)));r.shuffle(order)
        f=p/f"part-{k}.bin";f.write_bytes(b"".join(motifs[i]+r.randbytes(1537+k)+b"ABC"*512 for i in order));files.append(f)
    original={f:f.read_bytes() for f in files}
    _,log=package(p/"new",files)
    d=p/"new"/"shared.rngdict"
    info=run(gen,"--inspect-dictionary",d)[0]
    assert 1024<d.stat().st_size<=256*1024
    assert int(re.search(r"Pattern entries: (\d+)",info)[1])>0
    assert log.count("Progress AIO dictionary profile ")<=2
    assert log.count("Progress AIO shared Zstd ")<=2*len(files)
    m=re.search(r"independent package (\d+) bytes; selected package (\d+) bytes; savings (\d+) bytes",log)
    assert m and int(m[2])<int(m[1]) and int(m[2])==sum(x.stat().st_size for x in (p/"new").iterdir())
    for f in files:
        seed=p/"new"/(f.name+".rngseed");out=p/(f.name+".restored")
        run(gen,"--file",seed,"--dictionary",d,"--output",out);assert out.read_bytes()==original[f]
    # Explicit legacy option still emits supported older seed schemas.
    _,legacy=package(p/"legacy",files,"--legacy-seeds")
    assert "Progress AIO shared Zstd " not in legacy
    for f in files:
        seed=p/"legacy"/(f.name+".rngseed")
        assert seed.read_bytes()[3]<=24
        run(old or gen,"--verify","--file",seed,"--dictionary",p/"legacy"/"shared.rngdict")
    _,single_log=package(p/"single",[files[0]])
    assert "Progress dictionary: mining file 1/1" in single_log
    run(gen,"--verify","--file",p/"single"/(files[0].name+".rngseed"),"--dictionary",p/"single"/"shared.rngdict")
    assert all(f.read_bytes()==data for f,data in original.items())
    # All random files are deliberately unrelated. No fabricated padding.
    unrelated=[]
    for i in range(3):
        f=p/f"unique-{i}";f.write_bytes(r.randbytes(8192));unrelated.append(f)
    _,log=package(p/"empty",unrelated)
    assert (p/"empty"/"shared.rngdict").stat().st_size==42
    assert "AIO dictionary not needed" in log
    for f in unrelated:run(gen,"--verify","--file",p/"empty"/(f.name+".rngseed"))
    print("PASS nonempty useful table, exact budget and total bytes, old decoder option, independent fallback, unchanged originals")
