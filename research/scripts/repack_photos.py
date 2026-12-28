# SPDX-License-Identifier: GPL-3.0-or-later
"""V2-F6 stage C: choose public photos on Wikimedia Commons (list), later fetch them (fetch).

  repack_photos.py list <list.json>          metadata only, nothing is downloaded
  repack_photos.py fetch <list.json> <dir>   download, compare size and SHA-1

Two groups. "photo": originals from "Quality images", CC0 or public domain, taken with a camera.
"web": the 1280 px versions that Commons serves for other such photos, as pictures on web pages.

Downloads follow https://wikitech.wikimedia.org/wiki/Robot_policy (read 2026-12-28): one at a time, far
below 25 Mbit/s, standard thumbnail sizes, and after a 429 or 503 a wait of at least Retry-After.
"""
import hashlib, json, re, sys, time, urllib.parse, urllib.request
from collections import Counter
from pathlib import Path

AGENT = {"User-Agent": "repack-research/1.0"}
API = "https://commons.wikimedia.org/w/api.php?"
PHOTO_CAP, WEB_FILES, PER_AUTHOR, MAX_FILE = 300 << 20, 100, 3, 24 << 20


RATE, PATIENCE = 1_000_000, 5400      # bytes per second; seconds of waiting in all before giving up
waited = 0


def get(url):
    global waited
    for n in range(12):
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers=AGENT), timeout=90) as r:
                out, start = bytearray(), time.monotonic()
                while piece := r.read(1 << 16):
                    out += piece; time.sleep(max(0, len(out) / RATE - (time.monotonic() - start)))
                if r.headers.get("Content-Length") not in (None, str(len(out))): raise OSError("cut short")
                return bytes(out)
        except OSError as e:
            code = getattr(e, "code", None)
            if code is not None and code not in (429, 500, 502, 503, 504): raise
            after = e.headers.get("Retry-After", "") if code else ""
            wait = max(int(after) if after.isdigit() else 0, 60 * min(n + 1, 10) if code else 10); waited += wait
            print(f"{code or type(e).__name__}: waiting {wait} s (Retry-After {after or 'none'})", flush=True)
            if waited > PATIENCE: raise
            time.sleep(wait)
    raise OSError("gave up")


def order(name): return hashlib.sha256(("repack-photos-r0:" + name).encode()).hexdigest()


def candidates():
    """Every match of the search, up to the API's limit of 10,000, in batches of 50."""
    for band in ("filesize:<3000", "filesize:3000,8000", "filesize:8000,24000"):
        off = 0
        while off < 1000:
            q = dict(action="query", format="json", generator="search", gsrnamespace=6, gsrlimit=50, gsroffset=off, prop="imageinfo",
                     gsrsearch=f'filemime:image/jpeg incategory:"CC-Zero" incategory:"Quality images" {band}', gsrsort="create_timestamp_desc",
                     iiprop="size|url|sha1|user|extmetadata", iiextmetadatafilter="LicenseShortName|Model", iiurlwidth=1280)
            d = json.loads(get(API + urllib.parse.urlencode(q)))
            for p in d.get("query", {}).get("pages", {}).values():
                i = p["imageinfo"][0]; m = i.get("extmetadata", {}); lic = m.get("LicenseShortName", {}).get("value", "")
                if lic in ("CC0", "Public domain") and i["size"] <= MAX_FILE:
                    yield {"title": p["title"], "size": i["size"], "sha1": i["sha1"], "license": lic, "url": i["url"], "thumb": i.get("thumburl"),
                           "user": i["user"], "pixels": i["width"] * i["height"], "band": band}
            if "continue" not in d: break
            off += 50; time.sleep(.3)


def choose(out):
    seen = {c["title"]: c for c in candidates()}
    rows = sorted(seen.values(), key=lambda c: order(c["title"])); print("candidates", len(rows), Counter(c["band"] for c in rows))
    users, photo, web, total = Counter(), [], [], 0
    for c in rows:
        if users[c["user"]] >= PER_AUTHOR: continue
        if total + c["size"] <= PHOTO_CAP: photo.append(c); total += c["size"]; users[c["user"]] += 1
        elif len(web) < WEB_FILES and c["thumb"]: web.append(c); users[c["user"]] += 1
    keep = lambda c, u: {"title": c["title"], "license": c["license"], "url": c[u], **({"size": c["size"], "sha1": c["sha1"]} if u == "url" else {})}
    d = {"id": "commons-jpeg-r0", "source": "Wikimedia Commons", "chosen": time.strftime("%Y-%m-%d"), "authors": len(users),
         "photo": [keep(c, "url") for c in photo], "web": [keep(c, "thumb") for c in web]}
    out.write_text(json.dumps(d, ensure_ascii=False, indent=1) + "\n", "utf-8", newline="\n")
    print("photo", len(photo), f"{total / 2**20:.0f} MiB", "web", len(web), "authors", len(users), Counter(c["license"] for c in photo + web))
    s = sorted(c["size"] for c in photo); print("photo KiB min/median/max", s[0] >> 10, s[len(s) // 2] >> 10, s[-1] >> 10, "megapixels max", max(c["pixels"] for c in photo) / 1e6)


def fetch(lst, dst):
    d = json.loads(lst.read_text("utf-8")); dst.mkdir(parents=True, exist_ok=True)
    for g in ("photo", "web"):
        for n, r in enumerate(d[g]):
            p = dst / f"{g}-{n:03d}.jpg"
            if not p.exists(): p.write_bytes(get(r["url"])); time.sleep(1); print(p.name, flush=True)
            b = p.read_bytes()
            if b[:2] != b"\xff\xd8": sys.exit(f"{p.name}: not a JPEG")
            if g == "photo" and (len(b) != r["size"] or hashlib.sha1(b).hexdigest() != r["sha1"]): sys.exit(f"{p.name}: does not match the list")
            r["sha256"], r["bytes"] = hashlib.sha256(b).hexdigest(), len(b)
    lst.write_text(json.dumps(d, ensure_ascii=False, indent=1) + "\n", "utf-8", newline="\n")
    print("files", len(list(dst.iterdir())), f"{sum(p.stat().st_size for p in dst.iterdir()) / 2**20:.0f} MiB")


if __name__ == "__main__":
    if sys.argv[1] == "list": choose(Path(sys.argv[2]))
    else: fetch(Path(sys.argv[2]), Path(sys.argv[3]))
