"""Edge samples only (not used to choose anything): python edge.py <Evihcra.exe> <empty work dir>, from the repository root."""
import glob, gzip, json, subprocess, sys, zipfile
from pathlib import Path
sys.path.insert(0, "research/scripts")
import repack_ceiling as m
ev, w = sys.argv[1], Path(sys.argv[2]); w.mkdir(parents=True, exist_ok=True)
docs = b"".join(Path(p).read_bytes() for p in sorted(glob.glob("docs/*.md"))); (w / "docs.txt").write_bytes(docs)
for f in ("zip", "7z", "xz"):
    subprocess.run([ev, "create", str(w / "docs.txt"), "-o", str(w / ("evihcra-300." + f)), "--format", f, "--target", "300", "--lang", "en"], capture_output=True)
(w / "level0.gz").write_bytes(gzip.compress(docs, 0)); (w / "level9.gz").write_bytes(gzip.compress(docs, 9))
for p in sorted(w.iterdir()):
    r = m.trial_one({"id": p.name, "format": p.suffix[1:], "half": "-", "size": p.stat().st_size, "path": str(p)})
    print(p.name, r["size"], "medium", r["full"]["medium"][0], {k: f"{1 - v[1] / v[0]:.1%}" for k, v in r["trial"].items()})
