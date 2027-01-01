# Build status (recovery pass, 2026-12-10, container without QEMU)
Legend: **Impl** source written | **Built** compiles/links | **Unit** host test passes | **Runtime** booted/run on real kernel or hardware | **Not tested**.

| Item | Impl | Built | Unit | Runtime | Notes |
|---|---|---|---|---|---|
| Track A kernel (default build) | yes | yes (5,568,032 B kernel.elf) | host suites 26/26 | Not tested | no QEMU; 2 old `gui.c` indentation warnings |
| Track A `TESTDISK=1` build | yes | yes | ata_safety 10 checks | Not tested | VM test builds only |
| ATA write lock | yes | yes | yes | Not tested in VM | |
| `make test-host` exit codes | yes | - | negative test done | - | |
| Track B desktop (Wayland) | yes | yes, sha256 `610500c0...` (rebuilt 2026-12-12 with the new store UI) | tpad/disks/loop-check 0 failures | Not tested | |
| Track B desktop `WAYLAND=off` | yes | yes | - | Not tested | not a release build |
| Wayland compositor at runtime | pre-existing | yes | - | Not re-tested | earlier reports claim headless client runs; not repeated |
| Track B wallpapers | yes | yes (10 embedded) | headless frames differ, idx 5 viewed | Not tested on a booted system | |
| Unprivileged desktop service | yes | unit files parse | - | **Not tested** | key risk: DRM/evdev/tty as user `saaros` |
| `saaros-romount` helper | yes | yes, sha256 `3519a773...3af28` | 21 checks | **Not tested** under systemd | |
| `check_release.sh`, `stage_rootfs.sh` | yes | - | pass + 2 negative cases, fake rootfs | - | |
| `01`/`02` full ISO build | edited | Not run | - | Not tested | needs root + network + tools |
| `03` release split + SHA256SUMS | edited | - | fake-ISO test incl. tamper | Not tested with real ISO | |
| Security hardening (sysctl, nftables, integrity, cmdline) | yes | nft syntax ok | integrity tamper tests | Not tested | see SECURITY_MODEL.md |
| Brave dock icon + launch plumbing | yes | yes | headless click -> client started | Not tested | logo viewed in screenshot |
| Brave browser in the image | yes (01 script) | Not run | - | **Not tested** | needs Brave repo + real boot |
| Drivers (NIC, Wi-Fi iwd, BT, storage, GPU fw, audio, microcode) | yes (01 script) | Not run | check_drivers on fake rootfs | **Not tested** | no Wi-Fi/BT GUI yet |
| App store (launcher + saaros-pkg + Flatpak) | yes | yes | helper 14 checks; headless install/open flow with fakes | **Not tested** | needs Flathub + real boot |
| App Store window (design + UI) | yes | yes | headless frames, Figma compared | Not tested live | typing/scroll untested |
| App Store catalogue from Base44 App Store Studio (38 apps) + detail page, permissions, Remove | yes | host_store.c + store_ui.c compile (-Wall) | helper unchanged (14 checks not re-run) | **Not tested** | catalogue values not verified vs Flathub; see REGRESSION_REPORT |
| Integrity incl. symlinks/dirs | yes | - | 13 cases pass | Not tested | |
| BIOS/UEFI/Secure Boot boot | unchanged | - | - | Not tested | |
| Runtime resolution switching | partial (VBE only) | - | - | Not tested | limitation, see AUDIT_REPORT R1 |

Reproduce:
- `cd kernel-track-A && make && tools/run_host_tests.sh all`
- `cd linux-track-B/hosted && make && make saaros-romount && make tpad-test disks-test loop-check-test romount-test && cd .. && tools/check_release.sh`
- VM tests (needs qemu): `make TESTDISK=1 test`
Needs for Wayland build: libwayland-dev libxkbcommon-dev wayland-protocols pkg-config.

Release build 2026-12-12 (Ubuntu noble container, Wayland dev packages installed, no QEMU): `make` with Wayland OK (`wayland=1 walls=10`); `saaros-desktop` sha256 `610500c0...`, `saaros-romount` `3519a773...` (unchanged from before), `saaros-pkg` `5c274009...`; `tools/check_release.sh` OK; Track A host tests 28/28; `make pkg-test` 0 failures; headless frame of the store detail page from the Wayland binary viewed. NOT done: `01`/`02` ISO build (needs root build host + network + Brave repo), any boot, any runtime test.

Tests 2026-12-12 (after release rebuild, desktop sha256 `610500c0...`): `make store-ui-test` (new; scripted clicks against real host_store.c/store_ui.c/pkg_helper.c under ASan+UBSan, 31 checks), `make pkg-test`, tpad/disks/loop-check/romount tests, `tools/check_release.sh`, Track A host tests 28/28, web store jsdom test 9/9, `saaros-store` CLI with a stub helper (list/install/unknown id/usage). All pass. Still no QEMU/boot, no real flatpak, no real input device.

v0.9.5: HexoShield antivirus integrated (Track B). hexo-test 23/23, store-ui-test and pkg-test pass.

v0.9.7: HexoShield UI redesign (hexo_ui.c). Impl yes | Built: hexo_ui.c compiles (-w and via Makefile object rule) | Unit: not re-run (hexo-test covers engine only, unchanged) | Runtime: Not tested live. Verified only by a stub-window render harness (real gfx.o + fonts, fake clamscan, seeded history): all 7 pages drawn to PNG and viewed. The shipped `saaros-desktop` binary in this zip is the OLD build; rebuild (`make` in linux-track-B/hosted with Wayland deps) to get the new UI.

v0.9.8: HexoShield splash + watermark. Impl yes | Built: objects compile via cc and the harness links (full `make` not run) | Unit: not run | Runtime: Not tested live; splash (frozen frame) and watermark verified only in the stub render harness. The `saaros-desktop` binary in the zip is still the OLD build: rebuild to see the new UI.

v0.9.9: HexoShield additive watermark, folder picker, preferences + scheduled scan. Impl yes | Built: hexo_ui.c compiles standalone (-Wall clean of errors), harness links | Unit: none written for picker/settings/scheduler | Runtime: Not tested; pages rendered only in the stub harness (Overview, Settings, Picker, Protection). Clicking rows, saving ~/.hexoshield-settings and the scheduled scan trigger have NOT been exercised. Zip still ships the old saaros-desktop binary: rebuild.

v0.10.0: HexoShield rewritten in Rust + Quarantine. Impl yes | Built: `cargo build --release` 0 warnings; full `make WAYLAND=off` links saaros-desktop with the staticlib and `nm` shows hexo_poll / hexo_ui_pump / hexo_ui_open | Unit: `make hexo-test` = 2 Rust integration tests (engine incl. real-clamscan branch when installed, quarantine safety rules) PASS | Runtime: headless desktop opened HexoShield from the launcher (splash frame verified); scripted clicks/keys in a stub window verified the whole Threats -> confirm -> Quarantine -> Restore flow, Esc, Tab+Enter, Enter-on-Cancel. NOT done: Wayland build, booted ISO/QEMU run, real ClamAV in this container, scheduled scan firing, `check_release.sh`. The `saaros-desktop` binary in the zip is still the OLD C-HexoShield build: rebuild.

## Stabilization batch 1 (2026-12-27)
- HIGH, Files on read-only mounts: a name longer than 31 bytes ended the whole directory listing. Now only that entry is skipped (`hosted/host_disks.c`). New case in `host_disks_test.c`: fails on the old code, passes on the new. Built, Unit tested.
- Glass readability: panel and window tint now rises on bright backdrops (`gfx_mean_luma`, `glass_alpha`); launcher gets a near-solid backing in Glass. Built; launcher viewed in a headless frame. No measured contrast ratio; local highlights can still be weak.
- Launcher redraw: full-screen repaint only on animation, input, cursor blink, clock or update poll, not on every loop (`gui.c`). Built. CPU/frame-time gain Not measured.
- Tests: Track A host 32/32; Track B tpad, disks, loop-check, romount, pkg, store-ui, update, theme-policy, rust-backends, hexo targets exit 0; `check_release.sh` OK.
- Not tested: QEMU/vm_drive.py (no QEMU), booted ISO, real hardware.

## Firewall (2026-12-27)
- Added default-drop outbound chain to nftables.conf. `nft -c` OK. Namespace test: TCP 25/22/4444 and UDP 9999 refused; TCP 443/80/53 and UDP 53/123 allowed out. Not tested on a booted system.

## Firewall hardening (2026-12-27)
- CIS-style rules; new `tools/fw_test.sh`: 13/13 TCP cases PASS. IPv6, UDP and booted system not covered by it.

## Firewall defaults changed (2026-12-27, owner request)
- Now Ubuntu-style: incoming/forward deny, outgoing allow. Replaces the outbound port filter described above.

## HexoShield guard (2026-12-27)
- Background guard + firewall cut-off added; see SECURITY_MODEL.md. hexo_guard_test.sh passes; not tested on a booted system.

## Games app (2026-12-27)
- Track B launcher "Games": Snake, Chess (vs computer), Mines; original code (kernel-track-A/user/games.c, chess.h). Chess perft 3/4 from start matches (tests/chess_test.c). Menu, snake, chess board checked in headless frames; clicks/keys not tested.
- Games art added (chess cburnett GPLv2+, Twemoji CC BY 4.0), see kernel-track-A/assets/games/CREDITS.md. Chess board checked in headless frame.
- Games restyled per game (meadow snake, wood chess with move dots, beach mines); Twemoji art added. Headless frames checked.

## Batch 9 (2026-12-27)
- Version 0.9.4 -> 0.15.3; Glass context menu backing; Mines right-click flag.
- Wallpaper persists across a restart (headless hosted run: frames identical). Settings picker itself not clicked.
- Not done here: VM/ISO boot, QEMU disk tests, hardware tests.


## 2026-12-31 ISO shell quoting correction
- The first ISO attempt 52945057810 did not fail because of the final awk line. The actual parse error came from apostrophes around Signatures: Missing inside the outer single-quoted chroot bash -c script. Those apostrophes prematurely ended the script string, leaving the final awk double quote unmatched.
- Corrected the warning text to remove those nested apostrophes; retained the required closing single quote after the final awk command.
- Added CI bash -n validation for linux-track-B/tools/01_bootstrap.sh. The first CI run caught that my initial edit had removed the required closing quote; that was restored before this correction.
- VM/real-hardware boot remains untested; do not treat the ISO as boot-verified.


## 2026-12-31 recovery-shell release policy
- All three generated GRUB entries now include saaros.noshell; the ISO builder checks that all three entries contain it. This disables automatic tty2 and serial root shells on release boots.
- The explicit Diagnostics menu entry still provides the tty1 root shell via saaros.nodesktop. It is not the default boot path and is retained for bring-up; a stricter public release may remove that entry too.
- Source change is not runtime-tested; ISO rebuild and boot verification are still required.


## 2026-12-31 driver review
- The ISO driver gate checks broad PCI Wi-Fi families but did not identify RTL8723DE specifically. Added explicit non-fatal reporting for module rtw88_8723de and firmware rtw88/rtw8723d_fw.bin. Missing optional hardware support is reported rather than silently treated as tested.
- RTL8723DE module support is documented in Linux rtw88 source; actual availability in the selected Ubuntu HWE image and hardware operation remain unverified. See https://github.com/torvalds/linux/blob/master/drivers/net/wireless/realtek/rtw88/rtw8723de.c and https://cateee.net/lkddb/web-lkddb/RTW88_8723DE.html.


## 2026-12-31 ISO driver-gate follow-up
- ISO run 52953015520: rootfs bootstrap passed (including kernel 7.0.0-56 and Brave install); release gate passed; driver validation failed. Reported missing module names included xhci_pci, usb_storage, sdhci_pci, i2c_hid_acpi, hid_multitouch, intel_lpss_pci, virtio_gpu and audio modules; initrd checks also reported boot-critical modules missing.
- Inspection found the checker matched underscore module names only, although Linux module filenames commonly use hyphens, and it did not accept modules built into the kernel. It also used echo | grep -q, causing broken-pipe warnings. Updated check_drivers.sh to normalize underscore/hyphen aliases, accept built-ins for initrd checks, and avoid the echo/grep pipe. CI now syntax-checks the ISO scripts and driver checker.
- Corrected checker has not yet been exercised by a new ISO run. No ISO artifact or boot test is claimed.
- HexoShield updater review: current updater verifies downloaded assets against size/SHA-256 values in a manifest fetched from the same GitHub release; the manifest itself is not independently signed. This is documented as an authenticity gap, not cryptographic signature verification.
