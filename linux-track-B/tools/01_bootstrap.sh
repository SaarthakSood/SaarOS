#!/bin/bash
# Track B step 1: patched Ubuntu noble rootfs + HWE kernel + firmware + Secure Boot chain (needs root, debootstrap, internet).
# Security (CVE-2026-109518, apt reuses a cached .deb on retry): Acquire::Retries 0 is set BEFORE any apt run, apt is upgraded first,
# and noble-updates + noble-security are enabled. The release-pocket apt/kernel (6.8.0-31) is vulnerable/old - never ship it.
set -euo pipefail
OUT=${1:-$PWD/build}; mkdir -p "$OUT"
[ -x "$OUT/rootfs/usr/bin/apt-get" ] || debootstrap --components=main,universe --variant=minbase --include=initramfs-tools,xz-utils,casper,systemd-sysv,udev,kbd noble "$OUT/rootfs" http://archive.ubuntu.com/ubuntu
R="$OUT/rootfs"
for d in proc sys dev; do mountpoint -q "$R/$d" || mount --bind /$d "$R/$d"; done
cp /etc/resolv.conf "$R/etc/resolv.conf"
mkdir -p "$R/etc/apt/apt.conf.d"; echo 'Acquire::Retries "0";' > "$R/etc/apt/apt.conf.d/99saaros-noretry"
printf 'deb http://archive.ubuntu.com/ubuntu noble main universe\ndeb http://archive.ubuntu.com/ubuntu noble-updates main universe\ndeb http://security.ubuntu.com/ubuntu noble-security main universe\n' > "$R/etc/apt/sources.list"
DEBIAN_FRONTEND=noninteractive chroot "$R" bash -c '
  set -e
  apt-get update -q
  apt-get install -y -q --only-upgrade apt            # patched apt first (>= 2.8.4ubuntu0.1 on noble)
  apt-get install -y -q ca-certificates
  # plain http on purpose: package signatures are verified by apt (GPG), and some networks/proxies break HTTPS certificates
  apt-get update -q
  apt-get -y -q full-upgrade
  # initramfs: include (almost) all drivers, plus the boot-critical ones by name (NVMe incl. Intel VMD, SATA, USB 3 + UAS storage, SD readers)
  mkdir -p /etc/initramfs-tools/conf.d; echo MODULES=most > /etc/initramfs-tools/conf.d/saaros-modules
  printf "%s\\n" nvme vmd ahci xhci_pci xhci_hcd ehci_pci uhci_hcd usb_storage uas sdhci_pci mmc_block squashfs overlay isofs loop exfat vfat ntfs3 >> /etc/initramfs-tools/modules
  apt-get install -y -q --no-install-recommends linux-image-generic-hwe-24.04 linux-firmware shim-signed grub-efi-amd64-signed nftables gdisk e2fsprogs pciutils usbutils evtest dmidecode lshw less nano iproute2 libwayland-server0 libxkbcommon0 xkb-data
  # Office + Wayland client stack (LibreOffice runs as a window of the SaarOS desktop; cage = old kiosk fallback). Fonts: Latin + Devanagari.
  apt-get install -y -q --no-install-recommends libreoffice-writer libreoffice-calc libreoffice-impress libreoffice-gtk3 libreoffice-style-colibre cage fonts-liberation2 fonts-dejavu-core fonts-noto-core adwaita-icon-theme librsvg2-common shared-mime-info hunspell-en-us
  # Hardware support: extra kernel modules (more NIC/Wi-Fi/webcam/etc. drivers), Wi-Fi (iwd), Bluetooth, audio firmware/UCM, CPU microcode, modem/tether helpers, software GL
  kv=$(apt-cache depends linux-image-generic-hwe-24.04 | sed -n "s/.*Depends: linux-image-\\(.*-generic\\)/\\1/p" | head -1); echo "kernel flavour: $kv"
  apt-get install -y -q --no-install-recommends $(apt-cache show linux-modules-extra-$kv >/dev/null 2>&1 && echo linux-modules-extra-$kv) iwd wireless-regdb rfkill bluez alsa-utils alsa-ucm-conf firmware-sof-signed intel-microcode amd64-microcode iucode-tool usb-modeswitch usb-modeswitch-data libgl1-mesa-dri
  # App store backend: Flatpak (sandboxed apps) + the Flathub remote; installs go through saaros-pkg (catalog allowlist)
  apt-get install -y -q --no-install-recommends flatpak xdg-desktop-portal
  flatpak remote-add --system --if-not-exists flathub https://dl.flathub.org/repo/flathub.flatpakrepo
  # HexoShield (built-in antivirus): ClamAV scanner + signature updater. The desktop runs clamscan as the unprivileged user; signatures are bundled now and refreshed by freshclam (root, needs network)
  apt-get install -y -q --no-install-recommends clamav clamav-freshclam clamav-daemon
  freshclam --quiet || echo "WARNING: freshclam could not fetch signatures at build time; HexoShield will show 'Signatures: Missing' until the first update"
  # Brave browser from the official Brave apt repository (HTTPS; the key is fetched from Brave and apt verifies every package against it)
  apt-get install -y -q --no-install-recommends curl systemd-resolved polkitd
  curl -fsSLo /usr/share/keyrings/brave-browser-archive-keyring.gpg https://brave-browser-apt-release.s3.brave.com/brave-browser-archive-keyring.gpg
  echo "deb [signed-by=/usr/share/keyrings/brave-browser-archive-keyring.gpg] https://brave-browser-apt-release.s3.brave.com/ stable main" > /etc/apt/sources.list.d/brave-browser-release.list
  apt-get update -q
  apt-get install -y -q --no-install-recommends brave-browser
  test -x /usr/bin/brave-browser
  apt-get purge -y -q $(dpkg -l | awk "/^ii  linux-(image|modules|modules-extra|headers)-6\\./{print \$2}") || true
  apt-get -y -q autoremove --purge; apt-get clean
  apt --version; dpkg -l | awk "/^ii  linux-image-[0-9]/{print \$2,\$3}"'
for d in dev sys proc; do umount -l "$R/$d"; done
echo "rootfs ready: $R  (verify: apt >= 2.8.4ubuntu0.1, one linux-image 7.x)"
