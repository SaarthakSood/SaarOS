#!/bin/bash
# Track B step 3: split the live ISO into numbered parts + SHA256SUMS + launcher, and PROVE the parts stitch back to the same ISO.
# Usage: 03_split_release.sh <saaros_live.iso> <version> [out_dir] [part_size, default 400M]
set -euo pipefail
ISO=$(readlink -f "$1"); VER=$2; OUT=${3:-$PWD/release_out}; SZ=${4:-400M}; HERE="$(cd "$(dirname "$0")" && pwd)"
NAME="saaros_v${VER//./_}_live.iso"
rm -rf "$OUT"; mkdir -p "$OUT"; OUT=$(readlink -f "$OUT")
split -b "$SZ" -d -a 2 "$ISO" "$OUT/$NAME.part"                      # no second copy of the ISO: split reads the original
printf '%s  %s\n' "$(sha256sum "$ISO" | cut -d' ' -f1)" "$NAME" > "$OUT/SHA256SUMS"
( cd "$OUT"; sha256sum "$NAME".part* >> SHA256SUMS )
cp "$HERE/../release/saaros-run.sh" "$OUT/"
( cd "$OUT"; sha256sum saaros-run.sh >> SHA256SUMS )
# verify the manifest as written: every part and the launcher must match (the .iso line names the joined ISO, which is checked by the launcher)
( cd "$OUT"; grep -v "\.iso$" SHA256SUMS | sha256sum -c --quiet - ) || { echo "SHA256SUMS verification FAILED" >&2; exit 1; }
echo "SHA256SUMS verified for $(grep -vc "\.iso$" "$OUT/SHA256SUMS") files"
# proof: the launcher's own check, on symlinks to the parts (needs one extra ISO-sized temp file, no qemu)
T=$(mktemp -d); for f in "$OUT"/*; do ln -s "$f" "$T/$(basename "$f")"; done; rm "$T/saaros-run.sh"; cp "$OUT/saaros-run.sh" "$T/"
( cd "$T"; SAAROS_CHECK_ONLY=1 ./saaros-run.sh 4096 2 ); rm -rf "$T"
ls -la "$OUT"
