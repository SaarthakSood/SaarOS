#!/usr/bin/env python3
"""SaarOS wallpaper pipeline.

  wallpapers/*.jpg|png|webp|bmp   (any size, your originals)
        |  this script (needs Pillow): keep the aspect ratio, downscale to fit 1920x1080, baseline JPEG 4:4:4
        v
  assets/wall/NN_name.jpg         (what the kernel embeds; committed, so Pillow is only needed when you add images)
        |  tools/mkwallS.py (stdlib only, run by make)
        v
  build/walls.S                   (.incbin table linked into the kernel)

Usage: python3 tools/mkwall.py [src_dir=wallpapers] [out_dir=assets/wall]
"""
import os, re, sys

W, H = 1920, 1080                       # longest allowed size; the kernel maps the image to the screen (Fill / Fit / Stretch)
EXT = (".jpg", ".jpeg", ".png", ".webp", ".bmp")

def pretty(fn):
    s = os.path.splitext(fn)[0]
    s = re.sub(r"^wallpaper[_-]", "", s, flags=re.I)
    s = re.sub(r"[_-]\d{8,}$", "", s)            # trailing generator timestamp
    s = re.sub(r"^\d+[_-]", "", s)               # our own NN_ prefix
    s = re.sub(r"[_-]+", " ", s).strip().title()
    return s[:31] or "Wallpaper"

def main():
    src = sys.argv[1] if len(sys.argv) > 1 else "wallpapers"
    out = sys.argv[2] if len(sys.argv) > 2 else "assets/wall"
    files = sorted(f for f in (os.listdir(src) if os.path.isdir(src) else []) if f.lower().endswith(EXT))
    if not files:
        print("mkwall: no source images in", src); return 0
    try:
        from PIL import Image
    except ImportError:
        if any(f.endswith(".jpg") for f in os.listdir(out) if os.path.isdir(out)):
            print("mkwall: Pillow missing -> keeping existing", out, "(pip install pillow to add new wallpapers)"); return 0
        print("mkwall: need Pillow: pip install pillow"); return 1
    os.makedirs(out, exist_ok=True)
    for f in os.listdir(out):
        if f.endswith(".jpg"): os.remove(os.path.join(out, f))
    for i, f in enumerate(files):
        im = Image.open(os.path.join(src, f)).convert("RGB")
        s = min(W / im.width, H / im.height, 1.0)                 # shrink to fit the box, never upscale, never crop
        if s < 1.0: im = im.resize((max(1, round(im.width * s)), max(1, round(im.height * s))), Image.LANCZOS)
        name = f"{i:02d}_{pretty(f).lower().replace(' ', '_')}.jpg"
        im.save(os.path.join(out, name), quality=85, subsampling=0, optimize=True, progressive=False)
        print(f"mkwall: {f} -> {name}  ({os.path.getsize(os.path.join(out, name)) // 1024} KiB)  \"{pretty(f)}\"")
    return 0

if __name__ == "__main__":
    sys.exit(main())
