#!/bin/bash
# Fails if the built rootfs lacks the drivers/firmware a laptop needs, or the initrd lacks boot-critical drivers.
# Usage: check_drivers.sh <rootfs>     (02_make_live_iso.sh runs it before squashing)
set -uo pipefail
R=${1:?rootfs}; bad=0
KV=$(ls "$R/lib/modules" 2>/dev/null | sort -V | tail -1); [ -n "$KV" ] || { echo "no kernel modules in $R/lib/modules" >&2; exit 1; }
M="$R/lib/modules/$KV"
module_file() { printf '%s' "${1//_/-}"; }
builtin_mod() {
  local mod="$1" file; file=$(module_file "$mod")
  grep -qF "/$mod.ko" "$M/modules.builtin" 2>/dev/null || grep -qF "/$file.ko" "$M/modules.builtin" 2>/dev/null
}
have_mod() {
  local mod="$1" file; file=$(module_file "$mod")
  find "$M" -type f \( -name "$mod.ko*" -o -name "$file.ko*" \) -print -quit 2>/dev/null | grep -q . || builtin_mod "$mod"
}
in_initrd() {
  local list="$1" mod="$2" file; file=$(module_file "$mod")
  case "$list" in *"/$mod.ko"*|*"/$file.ko"*) return 0;; esac
  return 1
}
check() { local kind=$1; shift; for m in "$@"; do have_mod "$m" || { echo "MISSING $kind module: $m" >&2; bad=1; }; done; }
check ethernet     r8169 e1000e igc igb tg3
check usb-network  r8152 cdc_ether cdc_ncm ax88179_178a rndis_host ipheth
check wifi         iwlwifi ath9k ath10k_pci ath11k_pci mt7921e rtw88_pci rtw89_pci brcmfmac
check bluetooth    btusb btintel btrtl btmtk bluetooth
check storage      nvme ahci xhci_pci usb_storage uas sdhci_pci mmc_block
check filesystem   exfat ntfs3 vfat isofs squashfs overlay btrfs xfs
# Chipset-specific laptop drivers: report these separately so a broad image can still build, but do not silently claim coverage.
if have_mod rtw88_8723de; then echo "PRESENT optional laptop Wi-Fi: rtw88_8723de (RTL8723DE)"; else echo "WARNING optional laptop Wi-Fi missing: rtw88_8723de (RTL8723DE)"; fi
[ -f "$R/lib/firmware/rtw88/rtw8723d_fw.bin" ] && echo "PRESENT RTL8723DE firmware" || echo "WARNING RTL8723DE firmware missing: rtw88/rtw8723d_fw.bin"
check input        i2c_hid_acpi hid_multitouch intel_lpss_pci
check graphics     i915 amdgpu nouveau virtio_gpu
# Ubuntu's newer 7.0 HWE kernel splits the old snd_hda_codec_realtek module
# into snd_hda_codec_realtek_lib plus per-codec snd_hda_codec_alc* modules.
check audio        snd_hda_intel snd_usb_audio
if have_mod snd_hda_codec_realtek; then
  echo "PRESENT legacy Realtek HDA codec module"
elif have_mod snd_hda_codec_realtek_lib && {
  have_mod snd_hda_codec_alc260 || have_mod snd_hda_codec_alc262 ||
  have_mod snd_hda_codec_alc268 || have_mod snd_hda_codec_alc269 ||
  have_mod snd_hda_codec_alc662 || have_mod snd_hda_codec_alc680 ||
  have_mod snd_hda_codec_alc861 || have_mod snd_hda_codec_alc861vd ||
  have_mod snd_hda_codec_alc880 || have_mod snd_hda_codec_alc882
}; then
  echo "PRESENT split Realtek HDA codec modules"
else
  echo "MISSING audio module family: Realtek HDA codec (legacy or split modules)" >&2
  bad=1
fi
fw() { for f in "$@"; do ls "$R"/lib/firmware/$f >/dev/null 2>&1 || { echo "MISSING firmware: $f" >&2; bad=1; }; done; }
fw 'iwlwifi-*' 'rtl_nic' 'i915' 'amdgpu' 'brcm' 'intel' 'mediatek' 'rtw88' 'rtw89'
[ -x "$R/usr/libexec/iwd" ] || [ -x "$R/usr/lib/iwd/iwd" ] || { echo "MISSING iwd daemon" >&2; bad=1; }
[ -x "$R/usr/lib/bluetooth/bluetoothd" ] || [ -x "$R/usr/libexec/bluetooth/bluetoothd" ] || { echo "MISSING bluetoothd" >&2; bad=1; }
find "$R/lib/firmware/intel-ucode" -type f -print -quit 2>/dev/null | grep -q . || { echo "MISSING intel microcode" >&2; bad=1; }
find "$R/lib/firmware/amd-ucode" -type f -print -quit 2>/dev/null | grep -q . || { echo "MISSING amd microcode" >&2; bad=1; }
if command -v lsinitramfs >/dev/null; then
  ird=$(ls "$R"/boot/initrd.img-* 2>/dev/null | sort -V | tail -1); [ -n "$ird" ] || { echo "MISSING initrd" >&2; bad=1; }
  if [ -n "$ird" ]; then
    lst=$(lsinitramfs "$ird" 2>/dev/null)
    for m in nvme ahci xhci_pci usb_storage uas sdhci_pci squashfs overlay; do
      if ! in_initrd "$lst" "$m" && ! builtin_mod "$m"; then
        echo "initrd lacks boot-critical driver (not built-in): $m" >&2; bad=1
      fi
    done
  fi
else echo "WARNING: lsinitramfs not found, initrd contents NOT checked" >&2; fi
[ $bad -eq 0 ] && echo "driver check OK ($KV)" || { echo "DRIVER CHECK FAILED" >&2; exit 1; }
