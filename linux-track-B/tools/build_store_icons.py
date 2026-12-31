#!/usr/bin/env python3
"""Build rootfs-overlay/usr/local/share/saaros/store-icons.bin: one 44x44 straight-alpha ARGB logo per catalogue app, for the native App Store.
Run on a machine WITH internet, after tools/sync_store_catalog.py:   python3 tools/build_store_icons.py
Logos are the apps' own Flathub icons (https://dl.flathub.org/repo/appstream/x86_64/icons/128x128/<id>.png); each belongs to its project.
Offline / manual:  --dir DIR   uses DIR/<flatpak-id>.png instead of downloading.   Apps without an icon simply show the letter tile.
File format: "HXI1", u32 count, then per app: 96-byte NUL-padded id + 44*44 little-endian u32 ARGB."""
import sys, struct, pathlib, urllib.request, io, argparse
from PIL import Image
S = 44
ap = argparse.ArgumentParser(); ap.add_argument('--dir'); ap.add_argument('--tsv'); ap.add_argument('--out'); a = ap.parse_args()
base = pathlib.Path(__file__).resolve().parent.parent / 'rootfs-overlay/usr/local/share/saaros'
tsv = pathlib.Path(a.tsv) if a.tsv else base / 'store.tsv'; out = pathlib.Path(a.out) if a.out else base / 'store-icons.bin'
ids = [l.split('\t')[0] for l in tsv.read_text(encoding='utf-8').splitlines() if l and not l.startswith('#')]
ents, miss = [], []
for i in ids:
    try:
        if a.dir: raw = (pathlib.Path(a.dir) / (i + '.png')).read_bytes()
        else: raw = urllib.request.urlopen('https://dl.flathub.org/repo/appstream/x86_64/icons/128x128/%s.png' % i, timeout=20).read()
        im = Image.open(io.BytesIO(raw)).convert('RGBA').resize((S, S), Image.LANCZOS)
    except Exception as e:
        miss.append(i); continue
    px = b''.join(struct.pack('<I', (al << 24) | (r << 16) | (g << 8) | b) for r, g, b, al in im.getdata())
    ents.append(i.encode().ljust(96, b'\0') + px)
out.write_bytes(b'HXI1' + struct.pack('<I', len(ents)) + b''.join(ents))
print('wrote %d icons to %s; %d without icon (letter tile): %s' % (len(ents), out, len(miss), ', '.join(miss[:8]) + (' ...' if len(miss) > 8 else '')))
sys.exit(0 if ents else 1)
