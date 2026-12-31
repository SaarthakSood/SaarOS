#!/bin/bash
# Release gate for Track B binaries. Fails (exit 1) unless the built desktop is a current, Wayland-enabled build with wallpapers.
# Usage: tools/check_release.sh            (checks linux-track-B/hosted/saaros-desktop and saaros-romount)
set -uo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"; H="$HERE/../hosted"; K="$HERE/../../kernel-track-A"
D="$H/saaros-desktop"; R="$H/saaros-romount"; P="$H/saaros-pkg"; TP="$H/saaros-theme-policy"; bad=0
fail() { echo "CHECK FAILED: $*" >&2; bad=1; }
[ -x "$D" ] || { fail "missing $D (run: make -C linux-track-B/hosted)"; exit 1; }
[ -x "$R" ] || { fail "missing $R (run: make -C linux-track-B/hosted saaros-romount)"; exit 1; }
[ -x "$TP" ] || { fail "missing $TP (run: make -C linux-track-B/hosted saaros-theme-policy)"; exit 1; }
[ -x "$P" ] || { fail "missing $P (run: make -C linux-track-B/hosted saaros-pkg)"; exit 1; }
# 1. stale: no source the desktop is built from may be newer than the binary (list taken from hosted/Makefile SRC, so unrelated kernel files do not count)
KSRC=$(make -C "$H" -pn -s 2>/dev/null | sed -n 's/^SRC := //p' | head -1); KFILES=""; for n in $KSRC; do KFILES="$KFILES $K/src/$n.c"; done; [ -n "$KSRC" ] || fail "could not read SRC list from hosted/Makefile"
DSRC=$(ls $H/*.c $H/*.h | grep -vE '(_test|_helper)\.[ch]$|/romount\.h$' | tr '\n' ' ')
for pair in "$D:$DSRC $H/Makefile $KFILES $K/src/fontbin.S $K/include/*.h $K/user/* $K/assets/wall/*.jpg $K/tools/mkwallS.py" "$R:$H/romount_helper.c $H/romount_helper.h $H/romount.h" "$P:$H/pkg_helper.c $H/pkg_helper.h" "$TP:$H/theme_policy_helper.c"; do
  bin=${pair%%:*}; srcs=${pair#*:}
  newer=$(find $srcs -newer "$bin" -type f 2>/dev/null | head -3)
  [ -z "$newer" ] || fail "$(basename "$bin") is older than its sources (rebuild): $(echo $newer | tr '\n' ' ')"
done
# 2. Wayland really linked
readelf -d "$D" 2>/dev/null | grep -q 'libwayland-server' || fail "saaros-desktop does not link libwayland-server (non-Wayland build)"
# 3. the binary describes itself: wayland=1 and all wallpapers embedded
info=$(SAAROS_BUILDINFO=1 "$D" 2>&1) || fail "saaros-desktop would not run on this build host: $info"
want=$(ls "$K"/assets/wall/*.jpg 2>/dev/null | wc -l)
echo "$info" | grep -q "wayland=1" || fail "buildinfo says no Wayland: $info"
echo "$info" | grep -q "walls=$want\$" || fail "buildinfo wallpaper count != $want assets: $info"
[ $bad -eq 0 ] || exit 1
echo "release check OK: $info"; sha256sum "$D" "$R" "$P" "$TP"
