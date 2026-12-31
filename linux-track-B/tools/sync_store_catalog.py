#!/usr/bin/env python3
"""Build rootfs-overlay/usr/local/share/saaros/store.tsv from the SaarOS App Store Studio (Base44) catalogue.

  sync_store_catalog.py --url https://<app>.base44.app/api/public-routes/store-catalog   (download the export route)
  sync_store_catalog.py --json store_catalog_snapshot.json                              (offline: snapshot of SoftwareApp records)

Every row is validated again here (same id rule as pkg_valid_id in hosted/pkg_helper.c); bad rows are dropped and reported.
The generated file is only DATA: saaros-pkg still accepts an install only for ids listed in it, with a fixed flatpak command line.
Columns: id, name, category, description, version, size MB, developer, licence, homepage, permissions (comma separated); "-" = not provided.
"""
import argparse, json, re, sys, urllib.request

ID_RE = re.compile(r'^[A-Za-z0-9_-]+(\.[A-Za-z0-9_-]+){2,}$')
PERM_RE = re.compile(r'^--[a-z-]+=[A-Za-z0-9_./:@~-]+$')
HEADER = ("# SaarOS app catalog, generated from SaarOS App Store Studio by tools/sync_store_catalog.py. Do not edit by hand.\n"
          "# Columns: flatpak id, name, category, description, version, size MB, developer, licence, homepage, permissions. \"-\" = not provided.\n"
          "# Version, size and permissions are catalogue data and NOT verified against Flathub yet. Local policy: filesystem=host narrowed to home, device=all narrowed to dri, unknown ids dropped. Only ids listed here can be installed (enforced by saaros-pkg).\n")

# Local policy applied on top of the Studio data (so a re-sync cannot bring the problems back).
DENY_IDS = {'com.github.teejeezy.Timeshift'}  # not a real Flathub id; Timeshift is not distributed on Flathub
PERM_MAP = {'--filesystem=host': '--filesystem=home', '--filesystem=host-os': None, '--filesystem=host-etc': None,
            '--device=all': '--device=dri'}  # least privilege: home only, GPU only (no raw /dev access)

def narrow(perms):
    out = []
    for p in perms:
        p = PERM_MAP.get(p, p)
        if p and p not in out: out.append(p)
    return out

def clean(v, n):
    s = re.sub(r'\s+', ' ', str(v if v is not None else '')).strip()
    return (s or '-')[:n]

def rows_from_tsv(text):
    for line in text.splitlines():
        if not line or line.startswith('#'): continue
        c = line.split('\t') + ['-'] * 10
        yield dict(flatpak_ref=c[0], name=c[1], category=c[2], tagline=c[3], version=c[4], size_mb=None if c[5] == '-' else float(c[5]),
                   developer=c[6], license=c[7], homepage=c[8], permissions=[] if c[9] == '-' else c[9].split(','))

def main():
    ap = argparse.ArgumentParser(); ap.add_argument('--url'); ap.add_argument('--json'); ap.add_argument('-o', '--out', default='../rootfs-overlay/usr/local/share/saaros/store.tsv')
    a = ap.parse_args()
    if a.url:
        if not a.url.startswith('https://'): sys.exit('refusing non-https catalogue url')
        with urllib.request.urlopen(a.url, timeout=30) as r: recs = list(rows_from_tsv(r.read(2_000_000).decode('utf-8')))
    elif a.json: recs = json.load(open(a.json))
    else: sys.exit('give --url or --json')
    out, seen, bad = [], set(), []
    for r in recs:
        i = str(r.get('flatpak_ref') or '').strip()
        if not (5 <= len(i) <= 100 and ID_RE.match(i)) or i in seen or not r.get('name') or i in DENY_IDS: bad.append(i or '?'); continue
        seen.add(i)
        perms = narrow([p for p in (r.get('permissions') or []) if PERM_RE.match(str(p)) and len(p) <= 64])[:12]
        hp = str(r.get('homepage') or '')
        size = r.get('size_mb')
        out.append('\t'.join([i, clean(r['name'], 39), clean(r.get('category'), 23), clean(r.get('tagline'), 95), clean(r.get('version'), 23),
                              str(round(size)) if isinstance(size, (int, float)) else '-', clean(r.get('developer'), 39), clean(r.get('license'), 23),
                              clean(hp, 119) if hp.startswith('https://') else '-', ','.join(perms) or '-']))
    if len(out) > 64: sys.exit('catalogue has %d apps; host_store.c MAXAPPS is 64' % len(out))
    open(a.out, 'w', encoding='utf-8').write(HEADER + '\n'.join(out) + '\n')
    print('wrote %d apps to %s; dropped %d: %s' % (len(out), a.out, len(bad), ', '.join(bad) or 'none'))
main()
