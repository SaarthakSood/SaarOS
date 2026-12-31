#!/usr/bin/env python3
"""Mirror the official ClamAV databases into Cloudflare R2 (served by worker.js). Python 3 stdlib only.

  pip install cvdupdate && npm i -g wrangler          # once
  export CLOUDFLARE_API_TOKEN=... CLOUDFLARE_ACCOUNT_ID=...
  python3 cloudflare/sync.py --mirror-url https://hexoshield-clamav.<you>.workers.dev

Steps: cvdupdate downloads (one polite client instead of every user) -> every database header is checked -> only databases whose
version changed are uploaded (cdiffs first, .cvd next, status.json last, so status never points at a missing file).
Databases are signed by ClamAV; this script never signs or edits them.
"""
import argparse, json, os, re, shlex, subprocess, sys, time, urllib.request

NAMES = ("main", "daily", "bytecode")


def header(path):
    """Parse the 512-byte CVD/CLD header: ClamAV-VDB:build time:version:sigs:f-level:md5:dsig:builder:stime"""
    with open(path, "rb") as f:
        raw = f.read(512)
    f = raw.split(b"\0")[0].decode("latin1").split(":")
    if len(f) < 9 or f[0] != "ClamAV-VDB":
        raise ValueError(f"{path}: not a ClamAV database (bad header)")
    return {"built": f[1], "version": int(f[2]), "signatures": int(f[3]), "flevel": int(f[4]), "stime": int(f[8])}


def find_db(dbdir, name):
    for ext in ("cvd", "cld"):
        p = os.path.join(dbdir, f"{name}.{ext}")
        if os.path.isfile(p):
            if os.path.getsize(p) < 512:
                raise ValueError(f"{p}: too small, refusing to publish")
            return p
    raise FileNotFoundError(f"{name}.cvd/.cld not found in {dbdir}")


def supports_remote(wrangler):
    try:
        out = subprocess.run(shlex.split(wrangler) + ["r2", "object", "put", "--help"], capture_output=True, text=True, timeout=120)
        return "--remote" in (out.stdout + out.stderr)
    except Exception:
        return False


def previous_status(url):
    if not url:
        return {}
    try:
        with urllib.request.urlopen(url.rstrip("/") + "/status.json", timeout=15) as r:
            return json.load(r)
    except Exception:
        return {}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--dbdir", default=os.path.expanduser("~/.cvdupdate/database"), help="where cvdupdate keeps the databases")
    ap.add_argument("--bucket", default="hexoshield-clamav")
    ap.add_argument("--mirror-url", default="", help="public Worker URL; used to skip unchanged databases")
    ap.add_argument("--diff-days", type=int, default=3, help="upload .cdiff files modified within this many days")
    ap.add_argument("--wrangler", default="wrangler", help="wrangler command (e.g. 'npx wrangler')")
    ap.add_argument("--local", action="store_true", help="use wrangler's local R2 simulator (testing)")
    ap.add_argument("--skip-update", action="store_true", help="do not run cvdupdate (use files already in --dbdir)")
    ap.add_argument("--force", action="store_true", help="upload even if the version did not change")
    ap.add_argument("--dry-run", action="store_true")
    a = ap.parse_args()

    if not a.skip_update:
        subprocess.run(["cvdupdate", "config", "set", "--dbdir", a.dbdir], check=True)
        subprocess.run(["cvdupdate", "update"], check=True)

    dbs = {}
    for n in NAMES:
        p = find_db(a.dbdir, n)
        h = header(p)
        h.update(file=os.path.basename(p), size=os.path.getsize(p), path=p)
        dbs[n] = h
    prev = previous_status(a.mirror_url).get("databases", {})

    def put(key, path, ctype):
        cmd = shlex.split(a.wrangler) + ["r2", "object", "put", f"{a.bucket}/{key}", "--file", path, "--content-type", ctype]
        if a.local: cmd.append("--local")
        elif supports_remote(a.wrangler): cmd.append("--remote")   # wrangler 4 needs it; wrangler 3 is remote by default and rejects it
        print("upload", key, f"({os.path.getsize(path)} bytes)")
        if not a.dry_run:
            subprocess.run(cmd, check=True)

    changed = [n for n in NAMES if a.force or prev.get(n, {}).get("version") != dbs[n]["version"] or prev.get(n, {}).get("file") != dbs[n]["file"]]
    if not changed:
        print("nothing changed:", {n: dbs[n]["version"] for n in NAMES}); return 0

    cutoff = time.time() - a.diff_days * 86400
    for fn in sorted(os.listdir(a.dbdir)):
        p = os.path.join(a.dbdir, fn)
        if re.fullmatch(r"(?:main|daily|bytecode)(?:-\d{1,9}\.(?:cdiff|cvd|cld)|\.c[lv]d)\.sign|(?:main|daily|bytecode)-\d{1,9}\.cdiff", fn) and os.path.getmtime(p) >= cutoff:
            put(fn, p, "application/octet-stream")
    for n in changed:
        put(dbs[n]["file"], dbs[n]["path"], "application/octet-stream")

    status = {
        "updated": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "updated_epoch": int(time.time()),
        "total_signatures": sum(d["signatures"] for d in dbs.values()),
        "databases": {n: {k: d[k] for k in ("file", "version", "signatures", "built", "size", "stime")} for n, d in dbs.items()},
    }
    tmp = os.path.join(a.dbdir, ".status.json.tmp")
    with open(tmp, "w") as f:
        json.dump(status, f, indent=1)
    try:
        put("status.json", tmp, "application/json")
    finally:
        os.path.exists(tmp) and os.remove(tmp)
    print("done:", status["total_signatures"], "signatures, daily v%d" % dbs["daily"]["version"])
    return 0


if __name__ == "__main__":
    sys.exit(main())
