# DES-003 P2 timing on Windows: extract_archive with decoding x writing threads.
# usage: python -I -B p2_win_time.py SEEDARC_EXE BENCH_EXE TREE WORK OUT_JSONL [ROUNDS]
import json, os, shutil, subprocess, sys, time
exe, bench, tree, work, out = sys.argv[1:6]
rounds = int(sys.argv[6]) if len(sys.argv) > 6 else 3
os.makedirs(work, exist_ok=True)
combos = [(1, 1), (1, 4), (1, 8), (4, 8), (8, 8), (8, 16)]
with open(out, "a", encoding="utf-8") as log:
    for tier in ("fastest", "medium"):
        a = os.path.join(work, f"cargo-{tier}.sarc")
        if not os.path.exists(a):
            subprocess.run([exe, "compress", tree, "-o", a, "--tier", tier], check=True, stdout=subprocess.DEVNULL)
        for rnd in range(1, rounds + 1):
            for d, w in combos:
                o = os.path.join(work, "out")
                if os.path.exists(o):
                    shutil.rmtree(o)
                os.makedirs(o)
                r = subprocess.run([bench, "extract", a, o, str(d), str(w), "1"], capture_output=True, text=True)
                if r.returncode != 0:
                    print("FAIL", tier, d, w, r.stderr); sys.exit(1)
                rec = json.loads(r.stdout.strip().splitlines()[-1])
                rec.update({"tree": "cargo", "tier": tier, "round": rnd})
                log.write(json.dumps(rec) + "\n"); log.flush()
                print(tier, rnd, d, w, rec["wall_s"], flush=True)
        shutil.rmtree(os.path.join(work, "out"), ignore_errors=True)
