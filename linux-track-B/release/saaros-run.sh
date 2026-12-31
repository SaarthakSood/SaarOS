#!/usr/bin/env bash
# SaarOS one-command launcher (QEMU). Put this file, SHA256SUMS and ALL saaros_*_live.iso.partNN files in ONE folder, then:
#     ./saaros-run.sh [RAM_MB] [CPUS]          e.g.  ./saaros-run.sh 4096 4
# It (1) checks every part against SHA256SUMS, (2) joins the parts into the ISO and checks the ISO hash, (3) starts QEMU with the RAM/CPUs you gave.
# Defaults: RAM 4096 MB, 2 CPUs. Options (environment variables): SAAROS_UEFI=1 (boot with OVMF), SAAROS_TCG=1 (no KVM), SAAROS_FULLSCREEN=1,
#     SAAROS_VIDEO=std (use plain VGA if virtio-vga gives a black screen), SAAROS_CHECK_ONLY=1 (only stitch+verify), QEMU_EXTRA="..." (extra qemu args).
# Persistence: a sparse data disk saaros-data.img (default 4 GB, SAAROS_DATA_MB / SAAROS_NODATA=1 to disable) keeps installed apps, Brave data and settings. Nothing else is written.
# SaarOS Live is read-only: nothing is written to any other disk. Close the QEMU window to power off.
set -euo pipefail
cd "$(dirname "$(readlink -f "$0")")"
RAM=${1:-4096}; CPUS=${2:-2}
die() { echo "ERROR: $*" >&2; exit 1; }
case "$RAM$CPUS" in *[!0-9]*|"") die "RAM and CPUS must be plain numbers, e.g. ./saaros-run.sh 4096 4";; esac
[ "$RAM" -ge 1536 ] || die "RAM must be at least 1536 MB (SaarOS Live + LibreOffice need it). Try 4096."
[ "$CPUS" -ge 1 ] || die "CPUS must be at least 1"
[ -f SHA256SUMS ] || die "SHA256SUMS is missing. Copy it next to this script."
command -v sha256sum >/dev/null || die "sha256sum not found (install coreutils)"
ISO=$(awk '/\.iso$/ {print $2; exit}' SHA256SUMS | sed 's/^\*//'); [ -n "$ISO" ] || die "SHA256SUMS has no .iso line"
ISO_SUM=$(awk -v f="$ISO" '$2==f || $2=="*"f {print $1; exit}' SHA256SUMS)
PARTS=$(awk '$2 ~ /\.part[0-9][0-9]$/ {print $2}' SHA256SUMS | sed 's/^\*//' | sort)

stitch() {
  if [ -f "$ISO" ] && [ "$(sha256sum "$ISO" | cut -d' ' -f1)" = "$ISO_SUM" ]; then echo "[ok] $ISO already complete and verified"; return; fi
  [ -n "$PARTS" ] || die "$ISO is missing/damaged and SHA256SUMS lists no parts"
  echo "[1/3] checking parts ..."
  n=0; for p in $PARTS; do
    [ -f "$p" ] || die "missing part: $p  (all parts must be in this folder)"
    want=$(awk -v f="$p" '$2==f || $2=="*"f {print $1; exit}' SHA256SUMS); got=$(sha256sum "$p" | cut -d' ' -f1)
    [ "$want" = "$got" ] || die "part damaged or incomplete: $p  (download it again)"
    n=$((n+1)); echo "    $p ok"
  done
  echo "[2/3] joining $n parts -> $ISO (in order: $(echo $PARTS | tr ' ' ','))"
  rm -f "$ISO.tmp"; for p in $PARTS; do cat "$p" >> "$ISO.tmp"; done
  [ "$(sha256sum "$ISO.tmp" | cut -d' ' -f1)" = "$ISO_SUM" ] || { rm -f "$ISO.tmp"; die "joined ISO hash does not match SHA256SUMS (parts are from different builds?)"; }
  mv "$ISO.tmp" "$ISO"; echo "[ok] $ISO verified"
}
stitch
[ -z "${SAAROS_CHECK_ONLY:-}" ] || { echo "check only: done"; exit 0; }

command -v qemu-system-x86_64 >/dev/null || die "qemu not installed. Ubuntu/Debian: sudo apt install qemu-system-x86 ovmf   (Fedora: sudo dnf install qemu-system-x86 edk2-ovmf)"
avail=$(awk '/MemAvailable/ {print int($2/1024)}' /proc/meminfo 2>/dev/null || echo 0)
if [ "$avail" -gt 0 ] && [ "$RAM" -gt $((avail * 85 / 100)) ]; then
  RAM=$((avail * 85 / 100)); echo "[warn] host has only ${avail} MB free: RAM lowered to ${RAM} MB"; [ "$RAM" -ge 1536 ] || die "not enough free RAM on this computer (${avail} MB free). Close programs and retry."
fi
hostcpus=$(nproc 2>/dev/null || echo 1); [ "$CPUS" -le "$hostcpus" ] || { echo "[warn] host has $hostcpus CPUs: CPUS lowered"; CPUS=$hostcpus; }

if [ -z "${SAAROS_TCG:-}" ] && [ -r /dev/kvm ] && [ -w /dev/kvm ]; then ACCEL=(-enable-kvm -cpu host); echo "[3/3] KVM acceleration on"
else ACCEL=(-accel tcg,thread=multi -cpu max); echo "[3/3] no KVM (slow software emulation). Fix: sudo apt install qemu-kvm; sudo adduser \$USER kvm; log out and in"; fi

VIDEO=(-device virtio-vga); [ "${SAAROS_VIDEO:-}" != std ] || VIDEO=(-vga std)
UEFI=()
if [ -n "${SAAROS_UEFI:-}" ]; then
  code=""; for c in /usr/share/OVMF/OVMF_CODE_4M.fd /usr/share/OVMF/OVMF_CODE.fd /usr/share/edk2/ovmf/OVMF_CODE.fd /usr/share/qemu/OVMF.fd; do [ -f "$c" ] && { code=$c; break; }; done
  [ -n "$code" ] || die "OVMF not found (sudo apt install ovmf)"
  UEFI=(-drive "if=pflash,format=raw,readonly=on,file=$code")
fi
DATA=(); if [ -z "${SAAROS_NODATA:-}" ]; then [ -f saaros-data.img ] || truncate -s "${SAAROS_DATA_MB:-4096}M" saaros-data.img; DATA=(-drive "file=saaros-data.img,if=virtio,format=raw,serial=SAARDATA"); fi
DISPLAY_OPT=(); [ -z "${SAAROS_FULLSCREEN:-}" ] || DISPLAY_OPT=(-full-screen)
echo "Starting SaarOS: ${RAM} MB RAM, ${CPUS} CPU(s). Mouse: just move it into the window (USB tablet, no grab needed). Close the window to stop."
# shellcheck disable=SC2086
exec qemu-system-x86_64 -name SaarOS -m "${RAM}M" -smp "$CPUS" "${ACCEL[@]}" "${UEFI[@]}" \
  "${DATA[@]}" -cdrom "$ISO" -boot d "${VIDEO[@]}" "${DISPLAY_OPT[@]}" \
  -device qemu-xhci -device usb-kbd -device usb-tablet \
  -nic user,model=e1000 -serial file:saaros-serial.log -no-reboot ${QEMU_EXTRA:-}
