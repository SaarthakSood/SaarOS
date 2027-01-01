# Regression report (what changed, why, how it was checked)
Status words: **Implemented** (source written) / **Built** / **Unit tested** (host tests, mocks, no root, no boot) / **Runtime tested** (real boot or real hardware) / **Not tested**.
Nothing below is Runtime tested.

## C5 Track A ATA write lock
- Files: `src/ata.c`, `Makefile`, `tests/ata_safety_test.c`, `tests/mock/port.h`.
- Writes allowed only if: built with `-DSAAROS_TEST_DISK_WRITES` (`make TESTDISK=1`) AND hypervisor bit AND legacy IDE (not AHCI/NVMe) AND IDENTIFY model starts with `QEMU HARDDISK` / `VBOX HARDDISK` / `VMware Virtual IDE`. Default: always false. `make iso` refuses `TESTDISK=1`. QEMU test targets refuse to run without it.
- Implemented, Built (both modes, kernel links), Unit tested (mock IDE: default build never issues a write command even on a hypervisor with a QEMU disk; test build writes only for hypervisor+emulated model; real-model and no-hypervisor refused). Not tested in QEMU.
- Side effect: `fs_format`/saving on a real disk is impossible, as before on bare metal; in a VM it now needs a TESTDISK build. The shipped ISO build can no longer persist to a VM disk.

## C6 Test exit codes
- `tools/run_host_tests.sh` (new) checks each test's real exit code, plain and ASan/UBSan separately, 13 tests x 2. `make test-host` calls it. Negative test: a forced failure in `net_test.c` was reported FAIL (file restored). Makefile now uses bash + `pipefail`.
- Unit tested: 26/26.

## C1 Track B privilege
- Files: `rootfs-overlay/etc/systemd/system/{saaros-desktop.service,saaros-romount.socket,saaros-romount@.service,getty@tty1.service.d,getty@tty2.service.d,serial-getty@ttyS0.service.d}`, `hosted/{romount.h,romount_helper.c,romount_helper.h,host_disks.c,host.c}`, `tools/{02_make_live_iso.sh,stage_rootfs.sh}`.
- Desktop: `User=saaros`, groups video render input audio tty, `RuntimeDirectory=saaros`, NoNewPrivileges, RestrictSUIDSGID, LockPersonality, ProtectKernelModules, ProtectControlGroups. User is created in the rootfs by `02` (system user, nologin).
- Only root code: `saaros-romount` (socket-activated, one request per process). The client can only say `M <partition>` / `U <partition>`. Name must be a known disk prefix, lowercase+digits, end in a digit, and exist as a partition in sysfs. Target path, filesystems (ext4 noload, vfat, exfat, ntfs3, iso9660, btrfs nologreplay, xfs norecovery) and flags (RDONLY|NOSUID|NODEV|NOEXEC) are fixed in the helper. Read-only mount point moved from `/tmp/saaros-ro` to root-owned `/run/saaros-ro`.
- tty1 root autologin only with `saaros.nodesktop` (Diagnostics entry). tty2/ttyS0 root shells kept, off with `saaros.noshell`.
- `host.c` opens `/dev/tty` (the service's own VT) before `/dev/tty0` for KD_GRAPHICS, since tty0 is root-only.
- Unit tested: 21 checks in `romount_test.c` (hostile names, traversal, malformed/oversized requests, no mount for any refusal, fixed flags, client over a real AF_UNIX socket, helper unreachable -> no in-process mount). `host_disks_test` 0 failures (path expectation updated to `/run/saaros-ro`). Unit files parse under `systemd-analyze verify` (only complaint: binaries absent on the build host).
- **Not tested (important):** DRM master / `drmSetMaster` as non-root without logind, evdev access via `input` group, `/dev/fb0` fallback, tty ownership by `StandardInput=tty`, sound, LibreOffice under the new user, the cage kiosk fallback (needs a seat; likely broken as non-root), helper socket activation under real systemd, `SocketUser=saaros` ordering. If KMS master fails for a non-root user the desktop will not draw: first thing to check on a real boot (`journalctl -u saaros-desktop`, `saaros-diag`; escape: boot with `saaros.nodesktop` or use tty2).

## C3 Wayland build
- `hosted/Makefile`: default `make` fails with a clear message if wayland-server / xkbcommon / wayland-protocols / wayland-scanner are missing (checked: simulated missing deps -> rc 2, no binary). `make WAYLAND=off` = deliberate stub (warning printed). Switching mode recompiles `wlhost.o`. Binary reports `SAAROS_BUILDINFO=1 ./saaros-desktop` -> `wayland=1 walls=10`.
- Built both ways. **Wayland runtime not re-tested** (no Wayland client run in this pass). The compositor source is unchanged.

## C2 Track B wallpapers
- `hosted/Makefile` generates `build/walls.S` with Track A's `tools/mkwallS.py` from `kernel-track-A/assets/wall` (10 JPEGs). Track A is unchanged. Renderer is the hosted `wallpaper.c`/`jpeg.c` already linked. Test hook `SAAROS_WALLPAPER=<n>` (headless).
- Built; headless frames for index 0,1,5,10 differ and index 5 was inspected visually (correct image, panels over it). Persistence of the choice (`wall.cfg`) and the Settings UI path: Not tested.

## C4 ISO pipeline
- `tools/check_release.sh` (stale-source check by mtime, libwayland linked, buildinfo wayland=1 and wallpaper count = asset count). `02` runs it, then `stage_rootfs.sh` installs the fresh binaries, compares sha256 built vs staged, writes `build/staged.sha256`, creates autostart symlinks and checks them, and after mksquashfs compares the binary inside the squashfs with the built one. Committed overlay copy of `saaros-desktop` removed.
- Unit tested: gate pass / stale fails / no-Wayland fails; staging on a fake rootfs. **The full `01`+`02` ISO build was not run** (needs root, debootstrap, grub, squashfs tools, network): the chroot `useradd` step and the squashfs check are Not tested.

## Checksums
- `03_split_release.sh` now also hashes `saaros-run.sh` and verifies the written manifest (`sha256sum -c`). Unit tested with a fake ISO incl. tamper detection. Real 03 run: Not tested.

## Not changed on purpose
Resolution switching (R1), Track A kernel runtime, the compositor, ISO contents other than the above, version number.

## Security hardening (added after the recovery pass)
- Files: `rootfs-overlay/etc/sysctl.d/90-saaros-hardening.conf`, `etc/nftables.conf`, `usr/local/sbin/saaros-integrity`, `etc/systemd/system/saaros-integrity.service`, `tools/stage_rootfs.sh` (manifest + enable links), `tools/01_bootstrap.sh` (adds `nftables` package), `tools/02_make_live_iso.sh` (kernel cmdline).
- Unit tested: firewall syntax (`nft -c`); integrity check on a staged fake rootfs: clean = OK; swapped desktop binary, swapped helper, unit edited to `User=root`, and a dropped extra file are all detected (rc 1).
- Not tested: sysctl values applied on a booted kernel (some keys may not exist on the HWE kernel and are then ignored), nftables service start, integrity service ordering, kernel cmdline options on real hardware, whether LibreOffice/Wayland apps work with `ptrace_scope=2`.
- Symlinks are not covered by the integrity manifest (regular files only).

## Brave browser (added)
- Files: `assets/brave/*` (official logo + SOURCE.txt), `tools/mkbraveicon.py`, `hosted/icon_brave.c` (generated), `hosted/{host.c,wlhost.c,Makefile}`, `kernel-track-A/src/gui.c` (all changes inside `#ifdef HOSTED`; Track A kernel build/tests unchanged: kernel.elf size identical, no icon_brave symbol), `rootfs-overlay/usr/local/bin/{saaros-brave-embedded,saaros-run-brave,saaros-session}`, `rootfs-overlay/etc/systemd/network/20-wired.network`, sysctl, `tools/01_bootstrap.sh` (Brave repo + systemd-resolved), `tools/stage_rootfs.sh` (network units, resolv.conf).
- Built; dock screenshot shows the official logo; clicking the dock tile launched the configured client in headless mode. Not tested: Brave itself, the apt install (needs Brave's server), networking, Wi-Fi.

## Drivers (added)
- Files: `tools/01_bootstrap.sh` (initramfs modules, modules-extra, hardware packages), `tools/check_drivers.sh` (+ call in `02`), `rootfs-overlay/etc/iwd/main.conf`, `rootfs-overlay/usr/local/bin/saaros-wifi`, `tools/stage_rootfs.sh` (iwd enabled).
- Unit tested: check_drivers on fake rootfs incl. real `lsinitramfs`; stage + integrity with the new files; package names/versions resolved with apt on noble; kernel flavour detection line run.
- Not tested: the actual apt installs, initrd contents of a real build, Wi-Fi/Bluetooth/GPU/audio on any hardware.

## App store (added)
- Files: `rootfs-overlay/usr/local/share/saaros/store.tsv` (catalog), `hosted/{pkg_helper.c,pkg_helper.h,pkg_test.c,host_store.c}`, `hosted/{wlhost.c (fp:<id> launch),host.c (poll + test hooks),Makefile}`, `kernel-track-A/src/gui.c` (launcher entries, all under `#ifdef HOSTED`), units `saaros-pkg.socket`, `saaros-pkg@.service`, scripts `saaros-flatpak-run`, `saaros-store`, `tools/{01_bootstrap.sh (flatpak + flathub remote),stage_rootfs.sh,check_release.sh,check_store_catalog.sh}`.
- Also fixed: `getty.target.wants/getty@tty2.service` was a regular file copy (systemd ignores non-symlinks there); now a symlink.
- Unit tested: helper protocol with a mock flatpak (allowlist, hostile ids, option smuggling, URLs, oversize, no run on refusal, list). Headless desktop: launcher lists catalog, "Install VLC" calls the client with the right id, completion notification shows, label becomes "Open VLC", Open launches the runner with the id (fake client/runner). Track A kernel unchanged (same size, no store symbols); host tests 26/26.
- Not tested: real `flatpak`, `saaros-pkg` under systemd, any real app window, catalog ids against Flathub.

## Frontend / design pass and stress-test follow-up
- App Store window (`hosted/store_ui.c`, drawn into a desktop window via gui_ext_*): sidebar (Discover, Installed, categories with counts), header with search, app rows, empty states, busy state, footer note; dock tile (apps grid) + launcher entry. Hosted-only; Track A kernel unchanged (size differs only by the T_FAINT constant).
- `theme.h` T_FAINT #6C6E80 -> #8588A0 (WCAG AA: 3.3 -> 4.7 on raised). Affects both tracks' UI colour only.
- Settings showed "version 0.8.12"; now 0.9.4 and `kernel-track-A/tools/check_version.sh` guards it.
- Hosted Makefile now depends every object on all headers. Found because `check_release.sh` flagged a stale desktop after the theme.h change (the old Makefile did not rebuild).
- Integrity: symlinks + directories covered; `tools/test_integrity.sh`. SaarFS: `tests/fs_names_test.c`.
- Figma file (Foundations / Components / App Store screens) built with the Figma plugin; matches the implemented UI (compared by screenshot). Starter plan allows one variable mode, so the accent is a single default (violet).
- Unit/visual tested here: store window states (Discover, Installed, category, empty search) via headless frames. Not tested: real mouse use, keyboard typing into the search field on a booted system, wheel scrolling.

## App Store Studio (Base44) integration (added 2026-12-12)
- Chosen store: **SaarOS App Store Studio** (Base44 app `6b1c015a50445e287629bab5`, entity `SoftwareApp`, 39 apps with Flatpak ids). "SaarOS Portal (Copy)" is a marketing/hardware-report site, not a store. The website is NOT embedded in the OS (see its docs/APP_STORE_REDESIGN.md); only its catalogue data is used.
- Data path: Base44 route `/api/public-routes/store-catalog` (TSV export) -> `linux-track-B/tools/sync_store_catalog.py` (re-validates ids with the pkg_valid_id rule, drops bad rows) -> `rootfs-overlay/usr/local/share/saaros/store.tsv` (10 columns: id, name, category, description, version, size MB, developer, licence, homepage, permissions). Offline snapshot: `tools/store_catalog_snapshot.json`.
- Files changed: `hosted/host_store.c` (new fields, `host_store_remove`), `hosted/store_ui.c` (detail page with permissions in plain words, Remove button, sidebar pitch so 10 categories fit 480 px, footer text no longer claims "sandboxed"), `rootfs-overlay/usr/local/bin/saaros-store` (reads the extra columns), `store.tsv` regenerated, new `tools/sync_store_catalog.py`.
- Security boundary unchanged: `pkg_helper.c`/`pkg_helper.h` untouched; first column is still the allowlist; fixed flatpak argv; no shell; the UI only requests install/remove of a catalogue id.
- Checked: `host_store.c` and `store_ui.c` compile with `-Wall` (only old misleading-indentation warnings); `saaros-store` passes `bash -n`; generated catalogue: 39 ids, all match the helper's id rule, no duplicates.
- NOT run: full `make`, `make romount-test`/`pkg_test`, headless frame check of the detail page, any real boot, any real Flatpak install. Mouse/keyboard behaviour of the detail page is untested.
- Known data limits: version, size and permissions are sample values from the Base44 catalogue, not verified against Flathub; at least one id looks wrong (`com.github.teejeezy.Timeshift`). Run `tools/check_store_catalog.sh` with internet before release. No "update available" state yet (the installed version is not read from Flatpak).
- Offline web store (added 2026-12-12): `rootfs-overlay/usr/local/share/saaros/store-web/index.html` (single file, no network, no sign-in; Install/Remove only change saved page state), refreshed from store.tsv by `tools/build_store_web.py`; `saaros-store web` opens it in Brave. Checked: refresh script ran, shell syntax ok, JS parsed with node. NOT tested: opening it in Brave on a booted image, `saaros-store web`.
- Tests run 2026-12-12 (container, no QEMU, no Wayland dev packages): `make pkg-test` 0 failures; `make tpad-test disks-test loop-check-test romount-test` 0 failures; `make WAYLAND=off` builds. Headless frames (`SAAROS_HEADLESS`, launcher hook, new `SAAROS_STORE_DETAIL` hook, fake Flatpak app dir with 2 installed ids) viewed: Discover list shows 39 apps with 12 sidebar entries and Installed=2; detail page shows developer, version, size, licence, permissions in plain words with broad ones marked, Open+Remove for installed, Install for others. Found and fixed: uninitialised `line` buffer in `wrap_text` (stray character before the description); footer text too long. Web store: jsdom test, 9 checks pass (list, sidebar, search, detail, install/remove, empty states).
- Still NOT tested: real mouse clicks and keyboard in the native window, real `flatpak`, `saaros-pkg` under systemd, Wayland release build (`WAYLAND=off` binary was NOT kept: original prebuilt binaries restored; rebuild with Wayland before release), Brave opening the web store, boot.
- Release-grade build (2026-12-12): the stale prebuilt desktop binary was replaced by a fresh Wayland build containing the new store UI (`check_release.sh` passes); `saaros-pkg` binary rebuilt from unchanged `pkg_helper.c`. The ISO itself was not built and nothing was booted, so this is a release-ready source+binaries state, not a runtime-proven release.
- Extra test pass 2026-12-12: new `hosted/store_ui_test.c` (`make store-ui-test`): catalogue parse, install/remove through a fake client, busy/second-job refusal, notifications, helper allowlist with all 39 ids and hostile ids, row click -> detail, Back/Esc, search, Open/Remove/Install buttons, Installed tab, sidebar fits 480 px. UBSan found a signed overflow in `signature()` (store_ui.c); fixed with unsigned arithmetic. Release binaries rebuilt after the fix (desktop sha256 `610500c0...`).

## App Store fixes (2026-12-12, after test pass)
- Dropped `com.github.teejeezy.Timeshift` (not a Flathub id). Catalogue now 38 apps.
- `tools/sync_store_catalog.py` now applies local policy: `--filesystem=host`->`home`, `--device=all`->`dri`, DENY_IDS list. Re-syncing keeps this.
- `store_ui_test.c` updated for 38 apps / VLC `--filesystem=home`; store-ui-test, pkg-test pass.
- Still unverified: versions, sizes, permissions vs real Flathub manifests; no real flatpak install tested.

## HexoShield integration (v0.9.5)
- New: hexo_engine.c, hexo_ui.c, hexo.h, hexo_test.c; dock action 18 + launcher entry + frame loop hooks; clamav in 01_bootstrap.sh; THIRD_PARTY_LICENSES.md.
- `make hexo-test` (ASan/UBSan): 23 checks pass, incl. REAL ClamAV 1.5.5 detecting EICAR through a local signature and ignoring a clean file; flagged file untouched; argv exact; busy/missing-engine/bad-path/crash/stop/long-line paths.
- Headless desktop frames rendered for all 5 pages and a live scan (Scan center log shows the FOUND line in red; Overview turns red; History records it).
- store-ui-test, pkg-test, check_release.sh still pass.
- NOT tested: real signature database (sandbox cannot reach ClamAV mirrors), freshclam update path, scanning on the live ISO, scanning mounted disks under /run/saaros-ro, performance on large trees.

## App Store logos (2026-12-12)
- host_store_icon() + store_ui.c draw logos from store-icons.bin; fallback = letter tile. tools/build_store_icons.py builds the bin (Flathub or --dir). Pipeline tested with SYNTHETIC placeholder PNGs (38/38 loaded, drawn in list + detail); real Flathub logos NOT fetched/tested (no network here). store-ui-test and pkg-test pass.

## v0.9.7 HexoShield UI (2026-12-12)
Changed: hosted/hexo_ui.c only (full rewrite of drawing + input). hexo.h/hexo_engine.c untouched, so hexo-test (23) should be unaffected but was NOT re-run. Checked: object compiles; headless render of all pages (Overview/Scan/Protection/Threats/Quarantine/Logs/Settings) with a stub canvas. Not checked: real clicks, Tab focus on a booted desktop, scan with real clamscan, Wayland full build, boot.

## v0.9.8 HexoShield splash/watermark
Changed: hosted/hexo_ui.c, new hosted/hexo_art.c (19 KB JPEG data), hosted/Makefile (OBJ + rule). Not checked: full make, hexo-test (hooks keep old tests splash-free), real timing/skip on a booted desktop.

## v0.9.9 HexoShield
Changed: hosted/hexo_ui.c only (watermark, picker, settings, scheduler). Risk to check first: sched_tick runs every frame and starts a scan by itself (only when Scheduled scan != Off); picker uses lstat/readdir on user-chosen paths (read-only); settings file written to $HOME. Not checked: all of the above at runtime, hexo-test, full make.

## v0.10.0 HexoShield -> Rust
Removed: hexo_engine.c hexo_ui.c hexo_art.c hexo_quar.c hexo.h hexo_test.c hexo_q_test.c. Added: hosted/hexoshield/ (Rust crate). Makefile: OBJ no longer lists hexo_*.o, new HEXO_LIB rule, link adds -lpthread -ldl. Risks to check first: (1) cargo must be installed in whatever builds the release (build scripts / check_release.sh may assume only cc); (2) Rust std is now linked into saaros-desktop (binary grew by ~2.5 MB); (3) host symbols unchanged; (4) quarantine and scheduled scan are new behaviour that touches user files only after an explicit confirm / only scans.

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
