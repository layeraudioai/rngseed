"""Repeatable AIO speed/size comparison on synthetic shared motifs.
Usage: python tests/aio_speed.py NEW_BUILD OLD_BUILD
No hard timing threshold: system speed varies.
"""
import pathlib, random, sys, tempfile, subprocess, time, os
suffix=".exe" if os.name=="nt" else ""
new,old=[pathlib.Path(arg).resolve() for arg in sys.argv[1:3]]
with tempfile.TemporaryDirectory() as tmp:
    root=pathlib.Path(tmp);r=random.Random(665)
    motifs=[r.randbytes(32768) for _ in range(32)]
    sources=[]
    for j in range(3):
        order=list(range(32));r.shuffle(order)
        f=root/f"file{j}.bin"
        f.write_bytes(b"".join(motifs[i]+r.randbytes(8192)+b"\0"*4096 for i in order))
        sources.append(f)
    results={}
    for label,build in [("old",old),("new",new)]:
        dest=root/label
        args=[build/("rngenc"+suffix),"--aio",dest,"--dict-limit-kib",256,"--level",12,"--threads",4,"--memory",1024,"--",*sources]
        start=time.monotonic()
        p=subprocess.run(list(map(str,args)),capture_output=True,timeout=300)
        seconds=time.monotonic()-start
        assert p.returncode==0,p.stderr.decode(errors="replace")[-6000:]
        size=sum(f.stat().st_size for f in dest.iterdir())
        results[label]=(seconds,size)
        for src in sources:
            restored=root/(label+"-"+src.name)
            p=subprocess.run(list(map(str,[new/("rnggen"+suffix),"--file",dest/(src.name+".rngseed"),"--dictionary",dest/"shared.rngdict","--output",restored])),capture_output=True)
            assert p.returncode==0 and restored.read_bytes()==src.read_bytes()
        print(label,round(seconds,3),"seconds;",size,"package bytes; all verified")
    print("Speedup:",round(results["old"][0]/results["new"][0],2),"x")
