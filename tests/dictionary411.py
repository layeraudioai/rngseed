"""Multi-source dictionary building regression; python tests/dictionary411.py BUILD."""
from pathlib import Path
import hashlib
import os
import random
import subprocess
import sys
import tempfile

build = Path(sys.argv[1]).resolve()
suffix = ".exe" if os.name == "nt" else ""
enc, gen = (build / (n + suffix) for n in ("rngenc", "rnggen"))

def run(*args, ok=True):
    p = subprocess.run([str(arg) for arg in args], capture_output=True, timeout=120)
    log = p.stderr.decode("utf-8", errors="replace")
    assert (p.returncode == 0) == ok, log
    return log

with tempfile.TemporaryDirectory() as tmp:
    d = Path(tmp)
    a = d / "source folder"
    b = d / "données"
    a.mkdir()
    b.mkdir()
    x, y = a / "first ﬁle.bin", b / "second file.bin"
    rng = random.Random(411)
    originals = {x: rng.randbytes(128*1024), y: rng.randbytes(128*1024)}
    for file, data in originals.items():
        file.write_bytes(data)
    dictionary = d / "test dictionary.rngdict"
    log = run(enc, "--make-dictionary", dictionary,"--dict-raw",x, y, x)
    assert "Progress dictionary: file 1/3" in log
    assert "Progress dictionary: complete" in log
    corpus = dictionary.read_bytes()
    assert corpus == originals[x] + originals[y]
    assert hashlib.sha256(corpus).hexdigest() in log
    run(enc, "--make-dictionary", dictionary,"--dict-raw",y, ok=False)
    assert dictionary.read_bytes() == corpus
    run(enc, "--make-dictionary", x,"--dict-raw",y, ok=False)
    missing = d / "missing file.bin"
    failed = d / "failed.rngdict"
    run(enc, "--make-dictionary", failed,"--dict-raw",x, missing, ok=False)
    assert not failed.exists()
    for file, data in originals.items():
        assert file.read_bytes() == data
    target = d / "target.bin"
    target.write_bytes(corpus[4321:180000])
    seed = d / "seed.rngseed"
    restored = d / "restored.bin"
    run(enc, target, 12, "--codec", "patterns", "--dictionary", dictionary, "--file", seed)
    run(gen, "--file", seed, "--output", restored, ok=False)
    assert not restored.exists()
    run(gen, "--file", seed, "--dictionary", dictionary, "--output", restored)
    assert restored.read_bytes() == target.read_bytes()
    assert not list(d.glob(".rngseed-tmp-*"))
    print("PASS multi-file Unicode corpus, deduplication, SHA-256, no overwrite, missing-source cleanup, and restoration", flush=True)
    print(f"Dictionary reference: {target.stat().st_size} bytes -> {seed.stat().st_size} byte seed", flush=True)
