"""Exercise the CLI operations used by the GUI queue, with 4.2.0.66.69.31416 binaries."""
import os
from pathlib import Path
import random
import subprocess
import sys
import tempfile
build=Path(sys.argv[1]).resolve()
suffix=".exe" if os.name=="nt" else ""
enc,gen=(build/(name+suffix) for name in ("rngenc","rnggen"))
def run(*args,ok=True,cwd=None):
    p=subprocess.run([str(a) for a in args],capture_output=True,cwd=cwd,timeout=120)
    assert (p.returncode==0)==ok,(args,p.stderr.decode(errors="replace"))
    return p
for exe in (enc,gen):
    assert run(exe,"--version").stdout.strip()=="RNGSeed 4.2.0.66.69.31416\u0305".encode("utf-8")

with tempfile.TemporaryDirectory() as tmp:
    p=Path(tmp)
    source=p/"source folder";other=p/"other sources"
    outputs=p/"seeds";restored=p/"restored files"
    for path in (source,other,outputs,restored):path.mkdir()
    rng=random.Random(412)
    common=rng.randbytes(128*1024)
    data={
        source/"first.bin":common[:100000],
        other/"second 文件.bin":common[10000:110000],
        other/"first.bin":common[20000:90000],
        source/"third.bin":common[25000:125000],
    }
    for name,content in data.items():name.write_bytes(content)
    corpus=source/"reference.bin";corpus.write_bytes(common)
    dictionary=p/"one shared.rngdict"
    run(enc,"--make-dictionary",dictionary,"--dict-raw",corpus,*data.keys())
    # New seeds individually use the same compression settings and dictionary.
    existing=outputs/"first.bin.rngseed";existing.write_bytes(b"keep existing")
    jobs=[]
    reserved={existing.name.casefold()}
    for original in data:
        name=original.name+".rngseed";i=2
        while name.casefold() in reserved:
            name=f"{original.name} ({i}).rngseed";i+=1
        reserved.add(name.casefold())
        seed=outputs/name
        short=run(enc,original,12,"--codec","patterns-fast","--file",seed,"--short",200,"--print-seed","--minify","off","--rng","0.0000","--lossy","0.0000","--dictionary",dictionary,"--progress","--threads",8,"--memory",1024)
        assert short.stdout.strip().startswith(b"RO.") and len(short.stdout.strip())<=200
        run(gen,"--verify",short.stdout.decode().strip(),"--dictionary",dictionary,"--progress","--threads",8,"--memory",1024)
        jobs.append((original,seed))
    assert len({j[1] for j in jobs})==4 and existing.read_bytes()==b"keep existing"
    # Batch restore uses the output folder as the child working directory, with
    # no --output argument, preserving each seed's actual stored filename.
    success=failed=0
    for original,seed in jobs:
        target=restored/original.name
        collision=target.exists()
        old=target.read_bytes() if collision else None
        run(gen,"--file",seed,"--dictionary",dictionary,"--progress","--threads",8,"--memory",1024,cwd=restored,ok=not collision)
        if collision:
            failed+=1
            assert target.read_bytes()==old
        else:
            success+=1
            assert target.read_bytes()==data[original]
    assert (success,failed)==(3,1)
    # Corrupt or invalid seeds fail without preventing next queued item.
    run(gen,"--verify","--file",existing,ok=False)
    run(gen,"--verify","--file",jobs[-1][1],"--dictionary",dictionary)
    for original,content in data.items():assert original.read_bytes()==content
    assert not list(p.rglob(".rngseed-tmp-*"))
    print("PASS 4.2.0.66.69.31416 CLI compatibility, many-to-one dictionary, four individual fast short seeds with printable strings, Unicode paths, preserved existing seed, original filename restore, collision failure and later success, verification")
    print("4 seeds:",sum(seed.stat().st_size for _,seed in jobs),"bytes total (external dictionary excluded)")
