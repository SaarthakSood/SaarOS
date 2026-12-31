#!/bin/bash
# Copy the rootfs overlay and the FRESHLY BUILT Track B binaries into a rootfs, enable autostart, and verify every step.
# Usage: stage_rootfs.sh <rootfs> <outdir>     (called by 02_make_live_iso.sh; also usable on a fake rootfs for testing)
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"; R=$1; OUT=$2; mkdir -p "$OUT"
cp -r "$HERE/../rootfs-overlay/." "$R/"
# --- stage the FRESHLY BUILT binaries (the overlay no longer carries a prebuilt copy), then prove the staged files are the built files ---
install -D -m0755 -o root -g root "$HERE/../hosted/saaros-desktop"  "$R/usr/local/bin/saaros-desktop"
install -D -m0755 -o root -g root "$HERE/../hosted/saaros-romount"  "$R/usr/local/sbin/saaros-romount"
install -D -m0755 -o root -g root "$HERE/../hosted/saaros-pkg"      "$R/usr/local/sbin/saaros-pkg"
install -D -m0755 -o root -g root "$HERE/../hosted/saaros-theme-policy" "$R/usr/local/sbin/saaros-theme-policy"
for f in saaros-desktop:usr/local/bin/saaros-desktop saaros-romount:usr/local/sbin/saaros-romount saaros-pkg:usr/local/sbin/saaros-pkg saaros-theme-policy:usr/local/sbin/saaros-theme-policy; do
  a=$(sha256sum "$HERE/../hosted/${f%%:*}" | cut -d' ' -f1); b=$(sha256sum "$R/${f#*:}" | cut -d' ' -f1)
  [ "$a" = "$b" ] || { echo "STAGING MISMATCH for ${f%%:*}: built $a != staged $b" >&2; exit 1; }
  echo "$a  ${f#*:}" >> "$OUT/staged.sha256.new"
done
mv -f "$OUT/staged.sha256.new" "$OUT/staged.sha256"
# --- network for the browser: wired DHCP via systemd-networkd + resolved stub resolver ---
mkdir -p "$R/etc/systemd/system/multi-user.target.wants"
for u in systemd-networkd systemd-resolved iwd; do ln -sf /usr/lib/systemd/system/$u.service "$R/etc/systemd/system/multi-user.target.wants/$u.service"; done
ln -sf ../run/systemd/resolve/stub-resolv.conf "$R/etc/resolv.conf"
# --- autostart: the same symlinks "systemctl enable" makes, created directly so a failure can not be silent ---
mkdir -p "$R/etc/systemd/system/multi-user.target.wants" "$R/etc/systemd/system/sockets.target.wants"
ln -sf /etc/systemd/system/saaros-desktop.service "$R/etc/systemd/system/multi-user.target.wants/saaros-desktop.service"
ln -sf /etc/systemd/system/saaros-integrity.service "$R/etc/systemd/system/multi-user.target.wants/saaros-integrity.service"
ln -sf /usr/lib/systemd/system/nftables.service "$R/etc/systemd/system/multi-user.target.wants/nftables.service"
ln -sf /etc/systemd/system/hexoshield-guard.service "$R/etc/systemd/system/multi-user.target.wants/hexoshield-guard.service"
ln -sf /etc/systemd/system/saaros-theme.path "$R/etc/systemd/system/multi-user.target.wants/saaros-theme.path"
ln -sf /etc/systemd/system/saaros-data.service "$R/etc/systemd/system/multi-user.target.wants/saaros-data.service"
ln -sf /etc/systemd/system/saaros-pkg.socket "$R/etc/systemd/system/sockets.target.wants/saaros-pkg.socket"
ln -sf /etc/systemd/system/saaros-romount.socket  "$R/etc/systemd/system/sockets.target.wants/saaros-romount.socket"
[ -L "$R/etc/systemd/system/multi-user.target.wants/saaros-desktop.service" ] && [ -f "$R/etc/systemd/system/saaros-desktop.service" ] && [ -L "$R/etc/systemd/system/sockets.target.wants/saaros-romount.socket" ] && [ -f "$R/etc/systemd/system/saaros-romount.socket" ] || { echo "autostart links missing" >&2; exit 1; }
grep -q '^User=saaros' "$R/etc/systemd/system/saaros-desktop.service" || { echo "saaros-desktop.service does not run as saaros" >&2; exit 1; }
mkdir -p "$R/usr/local/share/saaros"
ROOTS="usr/local/bin usr/local/sbin usr/local/share/saaros etc/systemd/system etc/systemd/network etc/sysctl.d etc/iwd etc/nftables.conf etc/polkit-1/rules.d/50-saaros-power.rules"
echo "$ROOTS" | tr ' ' '\n' > "$R/usr/local/share/saaros/manifest.roots"
( cd "$R" && find $ROOTS -type f | grep -v -e '^usr/local/share/saaros/manifest\.' -e '^usr/local/sbin/saaros-integrity$' | sort | xargs sha256sum > usr/local/share/saaros/manifest.sha256
  find $ROOTS -type l -printf '%p -> %l\n' | sort > usr/local/share/saaros/manifest.links
  find $ROOTS -type d | sort > usr/local/share/saaros/manifest.dirs )
