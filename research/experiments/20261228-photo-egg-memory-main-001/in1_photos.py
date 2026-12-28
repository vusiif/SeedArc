"""Photos of 20261228-repack-timing-in1-001: only their sizes and dimensions are here, not the pictures.
Restoring needs no more than that. Packing also needs the number of nonzero coefficients; it is bounded
here by the highest count per byte seen in the measured files of 1 MiB and more."""
import json, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))
import photo_egg_memory as M
E = Path(__file__).parent; T = E.parent / "20261228-repack-timing-in1-001"
runs = [json.loads(x) for x in (E / "runs.jsonl").open()]
rate = [r["nonzero"] / r["size"] for r in runs if r["group"] == "pc" and r["size"] >= M.MIB]
print(f"nonzero per byte, {len(rate)} files: {min(rate):.2f} to {max(rate):.2f}")
seen = {r["file"]: r for r in (json.loads(x) for x in (T / "runs.jsonl").open()) if r["lib"] == "brunsli" and r["round"] == 0}
total = good = saved = 0
for d in map(json.loads, (E / "in1-dims.jsonl").open()):
    if not d["file"].startswith("photo"): continue
    H = [s >> 4 for s in d["samp"]]; V = [s & 15 for s in d["samp"]]
    mw, mh = -(-d["w"] // (8 * max(H))), -(-d["h"] // (8 * max(V))); b = sum(mw * mh * h * v for h, v in zip(H, V))
    s = seen[d["file"]]; nz = min(63 * b, int(max(rate) * d["size"]))
    r = {"size": d["size"], "blocks": b, "nonzero": nz, "words": 2 * nz + 3 * b + 4096, "packed": s.get("packed", d["size"])}
    p, u = M.pack_need(r), M.unpack_need(r); ok = p <= M.PACK and u <= M.UNPACK and d["size"] <= 32 * M.MIB
    total += d["size"]; good += ok * d["size"]; saved += ok * (d["size"] - r["packed"])
    if not ok or "packed" not in s or u > 200 * M.MIB: print(d["file"], f"{d['size']/M.MIB:.1f} MiB {d['w']}x{d['h']} pack <= {p/M.MIB:.0f}, restore {u/M.MIB:.0f}", "fits" if ok else "STORED", "" if "packed" in s else "(failed in India, counted as saving nothing)")
print(f"photo set: {good/total:.2%} of bytes within the limits, saves {saved/total:.2%}")
pc = [r for r in runs if r["group"] == "pc"]; small = [r for r in pc if r["size"] <= 32 * M.MIB]; fit = sum(r["size"] for r in small if M.pack_need(r) <= M.PACK and M.unpack_need(r) <= M.UNPACK)
print(f"PC files up to 32 MiB: {len(small)}, {fit/sum(r['size'] for r in small):.2%} of their bytes within the limits; largest need: pack {max(map(M.pack_need, small))/M.MIB:.0f}, restore {max(map(M.unpack_need, small))/M.MIB:.0f} MiB")
