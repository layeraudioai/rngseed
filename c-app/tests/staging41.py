"""Full CLI staging regression: python tests/staging41.py <build-dir>."""
import concurrent.futures as futures
import os
import pathlib
import random
import subprocess
import sys
import tempfile
import struct
import zlib

build = pathlib.Path(sys.argv[1]).resolve()
suffix = ".exe" if os.name == "nt" else ""
enc, gen = (build / (x + suffix) for x in ("rngenc", "rnggen"))
def run(*args, ok=True):
    proc = subprocess.run([str(a) for a in args], capture_output=True, timeout=180)
    msg = proc.stderr.decode(errors="replace")
    assert (proc.returncode == 0) == ok, (args, proc.returncode, msg)
    return proc.stdout, msg
for exe in (enc, gen):
    assert run(exe, "--version")[0].strip() == "RNGSeed 4.2.0.66.69.31416\u0305".encode("utf-8")
with tempfile.TemporaryDirectory() as scratch:
    p = pathlib.Path(scratch)
    stale = p / ".rngseed-tmp-stale"
    stale.mkdir()
    (stale / "data").write_bytes(b"must survive")
    source = p / "input spaced.bin"
    seed = p / "output.rngseed"
    restored = p / "restored.bin"
    prefix = random.Random(402).randbytes(45000)
    data = prefix * 7 + b"123456789" * 1500
    source.write_bytes(data)
    def clean():
        assert list(p.glob(".rngseed-tmp-*")) == [stale]
        assert (stale / "data").read_bytes() == b"must survive"
        assert source.read_bytes() == data
    for label, level, options in [
        ("AUTO first", 12, []), ("AUTO repeated", 12, []),
        ("Ultimate", 3, ["--ultimate", "--depth", "3"]),
        ("native LZ4", 3, ["--native-lz4"]),
        ("native Zstd", 3, ["--native-zstd"]),
        ("native XZ", 3, ["--native-xz"]),
        ("reversible shuffle", 3, ["--rng", "0.1"]),
        ("lossless minify", 3, ["--minify", "reversible"]),
    ]:
        _, log = run(enc, source, level, "--threads", 4, "--memory", 1024,
                     "--progress", "--file", seed, *options)
        assert "RNGSeed 4.2.0.66.69.31416 (pattern engine; unique-stage publication)" in log
        assert "Publishing verified seed" in log
        assert seed.read_bytes()[:4] in (b"RNG\x17", b"RNG\x18")
        run(gen, "--verify", "--file", seed)
        run(gen, "--file", seed, "--output", restored)
        assert restored.read_bytes() == data
        old = seed.read_bytes()
        assert "Final output already exists" in run(enc, source, 0, "--file", seed, ok=False)[1]
        assert seed.read_bytes() == old
        assert "Final output already exists" in run(gen, "--file", seed, "--output", source, ok=False)[1]
        restored.unlink()
        seed.unlink()
        clean()
        print("PASS", label, flush=True)
    # Metadata wrapper must select a fresh stage, not replace the raw seed.
    def png_chunk(kind, payload):
        return (struct.pack(">I", len(payload)) + kind + payload +
                struct.pack(">I", zlib.crc32(kind + payload) & 0xffffffff))
    img = p / "metadata.png"
    rows = random.Random(403)
    pixels = b"".join(b"\0" + rows.randbytes(128 * 3) for _ in range(128))
    sig = b"\x89PNG\r\n\x1a\n"
    ihdr = png_chunk(b"IHDR", struct.pack(">IIBBBBB", 128, 128, 8, 2, 0, 0, 0))
    idat = png_chunk(b"IDAT", zlib.compress(pixels))
    iend = png_chunk(b"IEND", b"")
    metadata = png_chunk(b"tEXt", b"Comment\0" + bytes(rows.randrange(32, 127) for _ in range(3000)))
    image = sig + ihdr + metadata + idat + iend
    img.write_bytes(image)
    _, log = run(enc, img, 0, "--codec", "raw", "--minify", "metadata", "--lossy", "10", "--file", seed)
    assert "Metadata candidate accepted" in log
    run(gen, "--file", seed, "--output", restored)
    assert restored.read_bytes() == sig + ihdr + idat + iend
    assert img.read_bytes() == image
    seed.unlink(); restored.unlink(); clean()
    print("PASS PNG metadata candidate selection", flush=True)
    # Explicit attempt to encode over the input.
    run(enc, source, 0, "--file", source, ok=False)
    clean()
    # Small printable seed round trip.
    tiny = p / "tiny.bin"
    tiny.write_bytes(b"abc" * 25)
    printed, _ = run(enc, tiny, 3)
    run(gen, printed.decode().strip(), "--output", restored)
    assert restored.read_bytes() == tiny.read_bytes()
    restored.unlink()
    # Corrupt seed must not leave an output or a private directory.
    run(enc, source, 0, "--file", seed)
    seed.write_bytes(seed.read_bytes()[:-1])
    run(gen, "--file", seed, "--output", restored, ok=False)
    assert not restored.exists()
    seed.unlink()
    clean()
    # Simultaneous processes writing the same destination: one must lose safely.
    def race():
        return subprocess.run([str(enc), str(source), "0", "--file", str(seed)],
                              capture_output=True, timeout=180).returncode
    with futures.ThreadPoolExecutor(2) as pool:
        jobs = [pool.submit(race) for _ in range(2)]
        assert sorted(j.result() for j in jobs) == [0, 1]
    run(gen, "--file", seed, "--output", restored)
    assert restored.read_bytes() == data
    clean()
    print("PASS printable, corrupted seed cleanup, same-output process race, stale folder and original preservation")
print("All 4.1 CLI staging tests passed")
