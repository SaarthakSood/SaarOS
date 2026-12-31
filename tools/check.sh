#!/bin/bash
# One command for both tracks:  tools/check.sh            (fast, ~3 min)
#                                CHECK_LIVE=1 tools/check.sh /path/saaros_live.iso   (also boots the Track B live ISO, ~3 min more)
# A change is only "done" when this prints ALL CHECKS PASSED. Needs: gcc make qemu-system-x86 xorriso grub-pc-bin grub-efi-amd64-bin ovmf python3-pil.
cd "$(dirname "$0")/.." || exit 2
T=$PWD/tools; A=$PWD/kernel-track-A; B=$PWD/linux-track-B; W=$(mktemp -d); pass=0; fail=0
ok(){ echo "  PASS  $1"; pass=$((pass+1)); }; bad(){ echo "  FAIL  $1"; fail=$((fail+1)); }
chk(){ if eval "$2" >"$W/last.log" 2>&1; then ok "$1"; else bad "$1"; tail -4 "$W/last.log" | sed 's/^/        /'; fi; }
echo "== Track A (own kernel) =="
chk "kernel builds, ISO builds (BIOS+UEFI)"            "make -C $A iso"
chk "selftest + persistence (make test, 0 failed)"      "make -C $A test | grep -a 'SELFTEST OK'"
chk "UEFI boot reaches the desktop (make test-uefi)"    "make -C $A test-uefi | grep -a 'UEFI TEST OK'"
ISO=$A/build/saaros_v0_9_0.iso
rm -f $W/d.img; qemu-img create -f raw $W/d.img 256M >/dev/null
n=$(python3 $T/shot.py $ISO 14 $W/bios.png bios $W/d.img 2>/dev/null); [ "${n:-0}" -gt 5000 ] && ok "BIOS boot shows the desktop ($n colours, not blank)" || bad "BIOS boot screen blank/black (colours=${n:-0})"
n=$(python3 $T/shot.py $ISO 40 $W/uefi.png uefi 2>/dev/null); [ "${n:-0}" -gt 5000 ] && ok "UEFI boot shows the desktop ($n colours, not blank)" || bad "UEFI boot screen blank/black (colours=${n:-0})"
rm -f $W/f.img; qemu-img create -f raw $W/f.img 64M >/dev/null
python3 $T/qtype.py $A/build/kernel.elf $W/f.img $W/f1.txt "format yes" "mkdir docs" "write notes.txt hello saaros" "write docs/a.txt inside folder" >/dev/null 2>&1
python3 $T/qtype.py $A/build/kernel.elf $W/f.img $W/f2.txt ls "cat notes.txt" "cat docs/a.txt" >/dev/null 2>&1
tr -d '\r' < $W/f2.txt | grep -aq "hello saaros" && tr -d '\r' < $W/f2.txt | grep -aq "inside folder" && ok "folder + files survive a reboot (SaarFS)" || bad "folder/file persistence"
echo "== Track B (Linux base + SaarOS desktop) =="
chk "hosted desktop builds (same gui.c/gfx.c as Track A)" "make -C $B/hosted"
( cd $B/hosted && SAAROS_HEADLESS=40 SAAROS_HOME=$W/sh ./saaros-desktop >/dev/null 2>&1 )
n=$(python3 -c "from PIL import Image; print(len(set(Image.open('/tmp/saaros_frame.ppm').convert('RGB').getdata())))" 2>/dev/null)
[ "${n:-0}" -gt 5000 ] && ok "hosted desktop renders ($n colours)" || bad "hosted desktop render"
chk "dock has the Office button (LibreOffice)"          "strings $B/hosted/saaros-desktop | grep -q 'Office (LibreOffice)'"
chk "session scripts + service wired"                    "grep -q saaros-session $B/rootfs-overlay/etc/systemd/system/saaros-desktop.service && test -x $B/rootfs-overlay/usr/local/bin/saaros-run-office && grep -q 'enable saaros-desktop' $B/tools/02_make_live_iso.sh"
chk "touchpad engine unit tests (make tpad-test)"       "make -C $B/hosted tpad-test"
if [ -n "$CHECK_LIVE" ] && [ -f "$1" ]; then
  n=$(python3 $T/shot.py "$1" 110 $W/live.png bios 2>/dev/null); [ "${n:-0}" -gt 5000 ] && ok "Track B live ISO boots to the desktop ($n colours)" || bad "Track B live ISO blank (colours=${n:-0})"
else echo "  skip  Track B live ISO boot (set CHECK_LIVE=1 and pass the ISO path)"; fi
echo; echo "$pass passed, $fail failed  (screenshots: $W/*.png)"
[ $fail -eq 0 ] && echo "ALL CHECKS PASSED" || { echo "CHECKS FAILED"; exit 1; }
