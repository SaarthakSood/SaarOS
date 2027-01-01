#!/bin/bash
# Track B step 2: live ISO, BIOS + UEFI + Secure Boot (Ubuntu signed shim/grub/kernel). READ-ONLY live system, never touches internal disks.
# Needs: squashfs-tools xorriso mtools dosfstools grub-pc-bin grub-efi-amd64-bin (host). Run as root after 01_bootstrap.sh and: make -C hosted && make -C hosted saaros-romount (check_release.sh refuses stale / non-Wayland binaries).
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"; OUT=${1:-$PWD/build}; R="$OUT/rootfs"
mkdir -p "$OUT/iso/casper" "$OUT/iso/boot/grub" "$OUT/iso/.disk" "$OUT/iso/EFI/ubuntu"
# --- release gate: the desktop binary must be a current, Wayland-enabled build with wallpapers (see check_release.sh) ---
"$HERE/check_release.sh"
"$HERE/check_drivers.sh" "$R"
"$HERE/stage_rootfs.sh" "$R" "$OUT"          # overlay + freshly built binaries + autostart links, each verified
# --- unprivileged desktop user (idempotent). Device access by group only; no password, no login shell. ---
chroot "$R" bash -c 'id saaros >/dev/null 2>&1 || useradd --system --user-group --create-home --home-dir /var/lib/saaros --shell /usr/sbin/nologin saaros
  for g in video render input audio tty; do getent group $g >/dev/null && usermod -aG $g saaros; done; id saaros'
KV=$(ls "$R"/boot/vmlinuz-* | sed "s/.*vmlinuz-//" | sort -V | tail -1)
cp "$R/boot/vmlinuz-$KV" "$OUT/iso/casper/vmlinuz"; cp "$R/boot/initrd.img-$KV" "$OUT/iso/casper/initrd"
echo "SaarOS Live" > "$OUT/iso/.disk/info"
rm -f "$OUT/iso/casper/filesystem.squashfs"
mksquashfs "$R" "$OUT/iso/casper/filesystem.squashfs" -comp zstd -Xcompression-level 3 -e boot -no-progress
# prove the squashfs (and therefore the ISO) holds exactly the built desktop binary
sq=$(unsquashfs -cat "$OUT/iso/casper/filesystem.squashfs" usr/local/bin/saaros-desktop | sha256sum | cut -d' ' -f1)
[ "$sq" = "$(sha256sum "$HERE/../hosted/saaros-desktop" | cut -d' ' -f1)" ] || { echo "squashfs desktop binary != built binary" >&2; exit 1; }
echo "verified: squashfs contains saaros-desktop $sq"
cat > "$OUT/iso/boot/grub/grub.cfg" <<'G'
set timeout=5
set default=0
menuentry "SaarOS Live (read-only, disks untouched)" {
    linux /casper/vmlinuz boot=casper noprompt noresume init_on_alloc=1 init_on_free=1 slab_nomerge randomize_kstack_offset=on vsyscall=none saaros.noshell console=tty0 console=ttyS0,115200
    initrd /casper/initrd
}
menuentry "SaarOS Live - Safe graphics (nomodeset)" {
    linux /casper/vmlinuz boot=casper noprompt noresume init_on_alloc=1 init_on_free=1 slab_nomerge randomize_kstack_offset=on vsyscall=none saaros.noshell nomodeset console=tty0 console=ttyS0,115200
    initrd /casper/initrd
}
menuentry "SaarOS Live - Diagnostics (no desktop, text shell + saaros-diag)" {
    linux /casper/vmlinuz boot=casper noprompt noresume init_on_alloc=1 init_on_free=1 slab_nomerge randomize_kstack_offset=on vsyscall=none saaros.noshell saaros.nodesktop console=tty0 console=ttyS0,115200
    initrd /casper/initrd
}
G
# Release policy: no automatic tty2/serial root recovery shells in any ISO menu entry.
[ "$(grep -c 'saaros.noshell' "$OUT/iso/boot/grub/grub.cfg")" -eq 3 ] || { echo "recovery shell policy missing from GRUB entries" >&2; exit 1; }
# Ubuntu's signed grub has prefix /EFI/ubuntu baked in: it reads /EFI/ubuntu/grub.cfg from the device it booted from
cat > "$OUT/stub.cfg" <<'G'
search --set=root --file /.disk/info
set prefix=($root)/boot/grub
configfile $prefix/grub.cfg
G
cp "$OUT/stub.cfg" "$OUT/iso/EFI/ubuntu/grub.cfg"
EFI="$OUT/iso/efi.img"; rm -f "$EFI"; dd if=/dev/zero of="$EFI" bs=1M count=8 status=none; mkfs.vfat -n SAAREFI "$EFI" >/dev/null
mmd -i "$EFI" ::EFI ::EFI/BOOT ::EFI/ubuntu
mcopy -i "$EFI" "$R/usr/lib/shim/shimx64.efi.signed.latest" ::EFI/BOOT/BOOTX64.EFI   # real file, the plain name is a dangling symlink
mcopy -i "$EFI" "$R/usr/lib/shim/mmx64.efi" ::EFI/BOOT/mmx64.efi
mcopy -i "$EFI" "$R/usr/lib/grub/x86_64-efi-signed/grubx64.efi.signed" ::EFI/BOOT/grubx64.efi
mcopy -i "$EFI" "$OUT/stub.cfg" ::EFI/BOOT/grub.cfg; mcopy -i "$EFI" "$OUT/stub.cfg" ::EFI/ubuntu/grub.cfg
# grub-mkrescue only to obtain the BIOS boot files (i386-pc, eltorito.img)
grub-mkrescue -o "$OUT/base.iso" "$OUT/iso" >/dev/null 2>&1
rm -rf "$OUT/bg"; xorriso -osirrox on -indev "$OUT/base.iso" -extract /boot/grub "$OUT/bg" >/dev/null 2>&1; chmod -R u+w "$OUT/bg"
for d in i386-pc x86_64-efi fonts locale themes; do [ -d "$OUT/bg/$d" ] && cp -r "$OUT/bg/$d" "$OUT/iso/boot/grub/"; done
rm -f "$OUT/saaros_live.iso"
xorriso -as mkisofs -r -V SAARLIVE -o "$OUT/saaros_live.iso" -J -joliet-long \
  -b boot/grub/i386-pc/eltorito.img -no-emul-boot -boot-load-size 4 -boot-info-table --grub2-boot-info \
  --grub2-mbr /usr/lib/grub/i386-pc/boot_hybrid.img -eltorito-alt-boot -e efi.img -no-emul-boot -isohybrid-gpt-basdat "$OUT/iso"
echo "ISO: $OUT/saaros_live.iso"
