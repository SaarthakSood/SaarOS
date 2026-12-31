# Next steps (ordered)
1. **First real/VM boot of the new Track B image** (needs root build host): `01_bootstrap.sh`, `make -C linux-track-B/hosted && make -C linux-track-B/hosted saaros-romount`, `02_make_live_iso.sh`, `03_split_release.sh`. Check `journalctl -u saaros-desktop`: does the desktop draw as user `saaros` (DRM master, evdev, tty)? If not, fix groups/ACLs/`TTYPath` before anything else; escape hatch = `saaros.nodesktop` entry or tty2.
2. Test the mount helper under systemd: click a partition in Files, confirm `ro` mount at `/run/saaros-ro/<dev>`, read a file, unmount.
3. Re-run Wayland clients (LibreOffice, gtk3 widget factory) as the unprivileged user; decide what to do with the cage kiosk fallback (cannot work without a seat as non-root).
4. Run `make TESTDISK=1 test`, `test-ahci`, `test-rodisk`, `test-nvme` in QEMU (they were not run here).
5. **DONE (2026-12-31):** all three release GRUB entries include `saaros.noshell`, disabling automatic tty2/ttyS0 root shells. The explicit Diagnostics entry still provides tty1 root access only when deliberately selected; this is retained as a bring-up escape hatch.
6. Wallpaper: check Settings picker and persistence (`wall.cfg`) in the hosted desktop.
7. Resolution switching on real hardware needs a GOP/KMS mode-set path in Track A; keep the Settings UI honest until then.
8. Warnings: remove `-w` from Track B kernel-source compiles step by step; fix `gui.c:1269,1275`; fix `host_ro_readdir` truncation (N7).
9. Add CI (none exists): host tests, `check_release.sh`, SHA256SUMS of ISO + source ZIP.
10. Track A (40%): UEFI GOP boot, xHCI HID, Linux compat.
11. Security phase 2: outbound firewall / per-app network namespace, LibreOffice sandbox (own user, no network), macro policy, desktop warning popup when `/run/saaros-integrity-FAILED` exists (not wired into the desktop yet; file only), kernel module signature enforcement check, optional AppArmor profiles. HexoShield updater still needs a detached signature for database-manifest.json and a pinned public key; current same-release SHA-256 checks are integrity checks, not publisher authentication.
12. Brave: first real boot test of `saaros-brave-embedded` inside the SaarOS compositor (check /tmp/saaros-brave.log); if Chromium needs wl_subcompositor, either add it to wlhost.c or ship Brave via the cage kiosk. Add Wi-Fi (iwd + password dialog). Add an AppArmor profile for Brave and set `apparmor_restrict_unprivileged_userns` back to 1. ISO grows by roughly 300-400 MB (Brave); check part count in 03.
13. Drivers: run `01`+`02` on a real build host and read the `check_drivers.sh` result; test Ethernet, Wi-Fi (`saaros-wifi`), Bluetooth, audio, touchpad, GPU on 2-3 real laptops. Build a Wi-Fi dialog and Bluetooth pairing page in the desktop. Decide on DKMS drivers (Broadcom wl, NVIDIA, Realtek) vs. documenting unsupported hardware.
14. App store (catalogue now synced from Base44 App Store Studio; first run `make`, `make pkg-test`/hosted tests and a headless frame of the detail page, then re-run `tools/sync_store_catalog.py --url <published route>` before release): (a) run `tools/check_store_catalog.sh` with internet and fix wrong ids; (b) real install/run of 2-3 apps on a booted image; (c) native Store window (categories, icons, descriptions, progress bar) instead of launcher entries; (d) persistence (a USB data partition) so installed apps and browser data survive reboot; (e) show each app's Flatpak permissions before install.
15. DONE (see STRESS_TEST_RESULTS.md): stress test reviewed; integrity gaps fixed; name-limit claim verified. Open from it: a runtime app registry so test apps need no kernel patch; fix the delete probe to use names <= 31 chars.
16. Design (see DESIGN_SYSTEM.md): Figma screens for Settings, Files, Launcher, Notifications; bundle real app icons for the Store; unify Settings sidebar icon style; keyboard focus ring on list rows; optional light theme; native Store details page (screenshots, permissions).

App Store logos (2026-12-12): native store now draws the app's own logo from `store-icons.bin`. Build it on a machine with internet: `python3 linux-track-B/tools/build_store_icons.py` (Flathub icons; or `--dir <folder of <id>.png>`), then rebuild the image. Without the file the store shows letter tiles. No logos are shipped in this zip (the sandbox cannot reach Flathub, and placeholder art would be fake).
Base44 UI: only the catalogue DATA was ever imported. The Base44 app's own look was never ported; send a screenshot/export to match it.

## After v0.10.1
1. Send the real SaarOS Store logo as a normal PNG (the MHT export corrupted it); the top bar shows an amber "S" tile until then.
2. Store: no mouse-wheel event in the compositor (scroll = Up/Down); "Just added" = last 5 catalogue entries; "Updates" is an honest placeholder.
3. HexoShield: signature update helper, real-time protection, threat detail/copy-path, scan-on-mount.
4. Nothing here was booted; only host tests, headless frames and the Rust/C test suites ran.

## After batch 1 (2026-12-27)
1. QEMU run of vm_drive.py scenarios; boot test of the ISO (desktop as user saaros).
2. Glass: context menu and side panels over windows; keyboard focus in launcher.
3. Files: longer names need a wider vfs_dirent_t (API change, design first).
4. Version string shows 0.9.4 while the archive is v0.15.3.

## Batch 9 (2026-12-27)
- Version 0.9.4 -> 0.15.3; Glass context menu backing; Mines right-click flag.
- Wallpaper persists across a restart (headless hosted run: frames identical). Settings picker itself not clicked.
- Not done here: VM/ISO boot, QEMU disk tests, hardware tests.


## 2026-12-31 driver review
- The ISO driver gate checks broad PCI Wi-Fi families but did not identify RTL8723DE specifically. Added explicit non-fatal reporting for module rtw88_8723de and firmware rtw88/rtw8723d_fw.bin. Missing optional hardware support is reported rather than silently treated as tested.
- RTL8723DE module support is documented in Linux rtw88 source; actual availability in the selected Ubuntu HWE image and hardware operation remain unverified. See https://github.com/torvalds/linux/blob/master/drivers/net/wireless/realtek/rtw88/rtw8723de.c and https://cateee.net/lkddb/web-lkddb/RTW88_8723DE.html.
