# SaarOS handoff (recovery pass)
Start here, then read DESIGN_SYSTEM.md (UI tokens, Figma link) and STRESS_TEST_RESULTS.md, SECURITY_MODEL.md (malware behaviour + open decisions), AUDIT_REPORT.md (what was wrong), REGRESSION_REPORT.md (what changed, how checked), BUILD_STATUS.md (what is proven), NEXT_STEPS.md.

State: v0.9.4 source plus the recovery changes. Version number unchanged. Original archive sha256 `6fcddd2b381e10af3fc7228f6af18d17b6b4b3161accc0aaaa80a2a7a5cccbd1`.

What is solid: all host/unit tests (Track A 26/26, Track B 4 suites, 0 failures), both kernel build modes, desktop builds with Wayland, wallpapers render in headless frames, release gate and staging logic.

What is NOT proven (do first): booting. Nothing was booted in this pass. The biggest risk is C1: the desktop now runs as user `saaros` and device access (DRM master, evdev, tty) has never been exercised that way. See NEXT_STEPS 1-2.

Behaviour changes to know:
- VM disk writes in Track A need `make TESTDISK=1`; QEMU `make test*` targets enforce it; `make iso` refuses it.
- Read-only disk mounts go through `/run/saaros-mount/ctl.sock` to `saaros-romount`; mount point is `/run/saaros-ro`.
- tty1 root shell only with `saaros.nodesktop`; tty2/ttyS0 root shells stay unless `saaros.noshell`.
- `make` in `linux-track-B/hosted` fails without Wayland dev packages; use `WAYLAND=off` deliberately.
- The overlay no longer contains a prebuilt `saaros-desktop`; build it, then run `02`.
- Track B wallpapers come from `kernel-track-A/assets/wall` via Track A's `mkwallS.py` (Track B depends on that path).

Apps: Brave (dock), LibreOffice (dock), App Store (Alt+Space, type `store`). See SECURITY_MODEL.md for each one's limits.

Layout: `kernel-track-A/` (Track A), `linux-track-B/` (Track B: `hosted/` desktop + helper + tests, `rootfs-overlay/`, `tools/`, `release/`), root `tools/` (check.sh, qtype.py, shot.py), root docs.

App Store (2026-12-12): the catalogue now comes from the Base44 project SaarOS App Store Studio (`tools/sync_store_catalog.py`, snapshot in `tools/store_catalog_snapshot.json`). Click an app row for the detail page (permissions, Remove). Not run yet: full make, unit tests, headless frames, boot. See REGRESSION_REPORT "App Store Studio (Base44) integration".

## v0.9.5 - HexoShield (2026-12-12)
Antivirus integrated under its own name HexoShield (not "SaarOS Defender"). Files: linux-track-B/hosted/hexo_engine.c (scanner child, log, history file ~/.hexoshield-history), hexo_ui.c (window), hexo.h, hexo_test.c (`make hexo-test`). Test hooks: SAAROS_HEXO_ENGINE/DB/PAGE/AUTOSCAN/HISTORY. Todo: quarantine design, signature update button via root helper, scheduled/idle scans, scan-on-mount for read-only disks, real-time (fanotify) later.

## v0.9.7 - HexoShield UI redesign (2026-12-12)
`linux-track-B/hosted/hexo_ui.c` rewritten to follow the "HexoShield Visual system" PDF: 7-item nav rail (Overview, Scan, Protection, Threats, Quarantine, Logs, Settings), Overview with status card + ring, amber "Scan folder" card, Recent activity feed, Protection layers with status chips (Active/On/Attention/Inactive/Disabled), metric cards, empty states, "scan-only" note, Tab/Enter keyboard focus ring. Engine (hexo_engine.c, hexo.h) unchanged. Window default 1000x640.
Deliberate deviations from the PDF: (1) layers are TRUTHFUL - real-time protection, behaviour monitor, web protection, ransomware shield, cloud intelligence do not exist, so they are NOT shown as "On"; only real layers (ClamAV, signatures, unprivileged desktop, firewall, integrity) plus "Real-time protection: Inactive". (2) Text on the amber card is dark ink (white on that amber fails WCAG AA). (3) "Recent activity" shows real scan history, not fake entries.
Not done: Quarantine is still an empty-state page (no remediation by design); "Choose folder" opens Scan (chips + typed path), no native file picker yet; light theme none.

## v0.9.8 - HexoShield splash + watermark (2026-12-12)
hexo_ui.c: loading screen with the PDF hero hexagon (hexo_art.c = generated 340x371 baseline JPEG, decoded with jpeg.c), step list with progress bar, 0.7 s fade-in, click/any key skips. Duration = max(HEXO_SPLASH_MIN_MS (3200, top of the splash block), sum of steps[].ms). TO ADD A START-UP FEATURE: add one line to `steps[]` (label, ms, run function); raise HEXO_SPLASH_MIN_MS to lengthen it. Procedural two-plate hexagon watermark behind every page (cards are 93% opaque so it shows faintly through); it pulses and its LED dots blink while scanning. Makefile: hexo_art.o added. Test hooks: SAAROS_HEXO_SPLASH_MS (0 = off), SAAROS_HEXO_SPLASH_FREEZE=<ms>; the existing SAAROS_HEXO_PAGE / AUTOSCAN hooks skip the splash so old tests behave as before.

## v0.9.9 - HexoShield: faint hero watermark, folder picker, preferences, scheduled scan (2026-12-12)
- Watermark = the PDF hero JPEG drawn ADDITIVELY on top of every page (only its light parts lift pixels; background/dark parts change nothing), `HEXO_WM_PCT` (default 30) in hexo_ui.c; pulses stronger while scanning. Replaces the earlier outline hexagons.
- Folder picker (page index NPAGE, not in the nav): Overview "Choose folder" and Scan "Browse" open it; lists non-hidden sub-folders (symlinks skipped), Up / Cancel / "Scan this folder", Up/Down scroll, Backspace = up, Esc = cancel.
- Settings page: Scheduled scan Off/Daily/Weekly (home folder, runs from hexo_ui_pump even with the window closed, not in the first 60 s after start, never while a scan runs; scan result notification comes from the engine) and Splash On/Off. Stored in ~/.hexoshield-settings (override SAAROS_HEXO_SETTINGS; test hook SAAROS_HEXO_SCHED_TEST skips the 60 s/30 s waits). SAAROS_HEXO_PAGE=7 opens the picker (test hook).
- STILL MISSING in HexoShield: quarantine/clean-up (needs a safe design + decision, currently scan-only by promise), signature update button (needs a small validated root helper, AGENTS rule 5), real-time protection (fanotify, root), scan-on-mount for read-only disks, scan exclusions, threat detail/copy-path.

## v0.10.0 - HexoShield is now 100% Rust, + Quarantine (2026-12-12)
- All HexoShield code lives in `linux-track-B/hosted/hexoshield/` (Rust, std only, no crates): engine.rs (ClamAV driver), quar.rs (quarantine), ui.rs (window), gfx.rs (FFI to kernel.h), abi.rs (exports `hexo_poll`, `hexo_ui_pump`, `hexo_ui_open`). The old C files (hexo_engine.c, hexo_ui.c, hexo_art.c, hexo_quar.c, hexo.h and their tests) are DELETED. Makefile builds the crate as a staticlib and links it (`-lpthread -ldl`). `linux-track-B/tools/hexoshield-prototype` (Python) is the original design reference, not part of the OS.
- Quarantine (opt-in): Threats page -> "Quarantine" per detected file -> confirm dialog (default focus = Cancel; Esc cancels) -> copy, fsync, size check, record in ~/.hexoshield-quarantine/index.tsv (atomic), then remove the original; any failure rolls back. Only regular files owned by the user, no symlinks, no hard-linked files, never overwrites on restore. Quarantine page: Restore / Delete (both confirm). Copies are mode 000, folder 0700. Scans themselves still NEVER change files. UI texts changed from "scan-only" to "Scans never change files / Quarantine asks first".
- Behavioural note: C `first_threat` used to drop one character too many; the Rust port returns the exact path part.
- Standalone copy for hand-over: HexoShield_Rust_bundle.zip (hexoshield/ + INTEGRATION.md).

## v0.10.1 - Store redesign (Base44 look) + HexoShield exclusions (2026-12-13)
- BUILD FIX: shipped `hexoshield/src/ui.rs` did not compile (a `#![allow(dead_code)]` sat mid-file). Moved to the top of the file; `cargo build --release --offline` and `make WAYLAND=off` now link, 3 `hexo_*` symbols exported.
- App Store (`hosted/store_ui.c`, rewritten, see `linux-track-B/STORE_UI_PORT.md`): layout/tokens from the Base44 "SaarOS Store" export (top bar, Discover/Browse/Installed/Updates, hero, featured card, chips, picks, grid cards, detail). Deliberately NOT the HexoShield look (no nav rail, no watermark): same polish rules, different structure. New this version: Tab focus ring + Enter/Space (HexoShield-style), Sort (A-Z / Size) on Browse and Installed, "More in <category>" on the detail page, installed count on the Installed tab. 37 checks in `make store-ui-test`.
- HexoShield scan exclusions: `engine.rs` (`excl_list/add/remove`, file `~/.hexoshield-exclusions`, hook `SAAROS_HEXO_EXCL`), passed to clamscan as escaped `--exclude-dir` / `--exclude` regexes, one argv entry each; root and relative paths refused, max 20, hand-edited file re-validated on read. Settings page card "Scan exclusions" (Add folder via the picker in "Exclude this folder" mode, Remove). Excluded files are NOT scanned; UI says so; the scan log notes active exclusions. New test `exclusions` in `tests/engine_quar.rs`.
- Still missing in HexoShield: signature update button (root helper), real-time protection, scan-on-mount, threat detail/copy-path (no clipboard API in the host yet).
- Tools used: `rtk` for command output, Rust toolchain 1.75 from apt (`apt-get update` first).

## v0.11.0 theme engine + Rust calculator (2026-12-14)
See THEME_ENGINE.md (engine, tokens, tests, NEXT list). New: kernel-track-A/src/theme_engine.c, HW_THEME=23, SVC 14 (Rust calc), linux-track-B/rust-backends/, saaros-theme-policy helper + saaros-theme.path. Palette tokens T_* are dynamic now: never use them in static initialisers.

## v0.12.0 Phase 1
See PHASE1.md. Tools needed on a build host: cargo/rustc, xorriso, mtools, grub-pc-bin, grub-efi-amd64-bin, libwayland-dev, libxkbcommon-dev, wayland-protocols, qemu-system-x86, ovmf.

## v0.12.1 Rust ELF validator (2026-12-17)
Standing rule from now: remaining work is written in Rust wherever possible (C stays only for boot/asm, drivers already in C, glue).
- NEW `linux-track-B/rust-backends/saar_elf` (no_std, no alloc, no panicking indexing). Port of `kernel-track-A/src/elf_parser.c`: same rules, same error codes, same `elf_info_t` layout. `src/elf_parser.c` is DELETED. `include/elf_parser.h` keeps the old C names (`elf_parse`, `elf_validate`, `elf_strerror`) and binds them to `saar_elf_*` with `__asm__` symbol names, so `linux.c` is unchanged.
- Linked through `saaros_rust` (Makefile `-u saar_elf_*`). Host test `tests/elf_parser_test.c` now links `libsaaros_rust.a` (std build; `tools/run_host_tests.sh` builds it). Rust unit tests: `cd linux-track-B/rust-backends && cargo test --release --offline -p saar_elf` (6 tests incl. 200k-iteration mutation fuzz).
- Fixed: host test `ata-testdisk` did not link (needs `src/fs.c`).
- Proven: `tools/run_host_tests.sh all` 30/30 (plain + ASan/UBSan); `make TESTDISK=1 test` SELFTEST OK + persistence OK; bare-metal boot via `-kernel` + shell: `linux lxhello` exit 42, `lxsegv` exception 14, `lxabort` signal 6, `lxdyn` (glibc dynamic) exit 42, no panic.
- NOT proven: `tests/vm_drive.py` scenarios (linux/linux2/linux3/...) fail in this sandbox because the GRUB default entry is `autogui` (desktop), so typed shell commands never reach the shell; not caused by this change, needs a look on a real VM host. `make vm-test` also cannot work as written (`guard-testdisk` + `iso` which refuses TESTDISK=1); use `make TESTDISK=1 iso-build`.
- Next (Rust): Phase 2 ELF app loader for NATIVE apps (load ELF from SaarFS/disk instead of flat .bin, Rust `saar_elf` already validates), then app install/launch from disk + SDK.

## v0.13.0 Task Manager (2026-12-19)
- NEW Rust crate `linux-track-B/rust-backends/saar_tm` (no_std+alloc): process model (sort by pid/name/cpu/mem/state, filter by name/PID, CPU% from tick deltas with u32 wraparound, summary, kill policy: self and zombies are protected). 21 unit tests incl. 10k random-update stress.
- NEW SVC kind 16 (`src/tm_bridge.c`, called from `syscall.c`): op 0 refresh, 1 sort, 2 filter, 3 summary, 4 row, 5 kill; arg = op | value<<8. `proc_t.cpu_ticks` is incremented in `proc_tick_preempt`. Memory column = heap (brk) only; real RSS needs a vmm page counter (not there yet).
- NEW app `user/taskmgr.c` (C window over the Rust model), launcher entry "Task Manager" (action 19), `gui_launch_request("taskmgr")`.
- Proven: `make TESTDISK=1 test` incl. 8 new taskmgr SVC checks, SELFTEST PASS; host tests 30/30; cargo tests. NOT proven: the window itself (never rendered in this sandbox) - open Task Manager from the launcher and check layout, sorting clicks, search typing, End task dialog.
- MCP delegation log (Sarthak33353 connector, `openrouter/free` router; default model and `:free` ids returned 404): model.rs (core logic) was good, compiled after trivial edits; ffi.rs first try had stub bodies, second try with strict feedback was correct; its tests had ~8 bugs (null-tests used a valid handle, nonexistent TmRow::default, wrong expected values) fixed by Claude; taskmgr.c: two attempts landed on a 1.7B model that spent all 8192 tokens on reasoning and returned no code, so Claude wrote the UI. Verdict: ok for isolated pure-logic functions, not for UI/integration code.

## v0.14.0 Fair multitasking (2026-12-20)
- NEW Rust crate `linux-track-B/rust-backends/saar_sched` (no_std, no alloc): CFS-style fair scheduler policy. Virtual runtime grows by 1000*1024/weight per tick (Linux nice weights, -20..19), `pick(mask)` returns the runnable slot with the lowest vruntime (ties round-robin), wake-ups/newcomers are clamped to `min_vr - 20 ticks` (no credit hoarding, no monopoly), `yield_slot` sends a yielder behind all other runnable slots. 11 unit tests incl. proportional share, no starvation at nice 19, 200k random ops.
- `src/proc.c`: `pick_next()` and `proc_run_slice()` now use it (weak symbols: without the crate it falls back to the old round-robin). Wake-ups are detected by diffing the runnable mask (`sched_seen`). `proc_create` inherits the parent's nice, `free_slot` removes the slot.
- BUG FIXED on the way: CPU time was only charged and preempted when the timer hit ring 3, so syscall-heavy tasks ran for free and fairness collapsed. `proc_tick(bool user)` (idt.c) now charges every tick; a tick that lands in the kernel sets `resched_pending` and `proc_resched_check()` (end of `linux_syscall`) switches on the way back to user mode. `proc_yield()` uses `saar_sched_yield` (otherwise the fair picker re-chose the yielder: `lxthread` test 16 caught that).
- NEW Linux syscalls: `getpriority`(140, returns 20-nice) and `setpriority`(141), PRIO_PROCESS only; `clock_gettime` CLOCK_PROCESS_CPUTIME_ID/CLOCK_THREAD_CPUTIME_ID (= ticks charged by the scheduler).
- NEW test program `lx/lxnice` (freestanding, prebuilt ELF committed): two busy children nice 0 vs 10 report CPU time; 2700 ms vs 310 ms (8.7x, weights say 9.3x), stable after every other lx test. Run: `linux lxnice` (exit 42 = pass).
- Task Manager: kill policy relaxed to "self and zombies are protected" (pid 1 is an ordinary process here; native apps get pid 1). Memory column still 0 B for native apps (no brk); needs the vmm page counter. Window height is capped at 440 by the desktop (`gui` limit 780x440).
- Proven: selftest 6 new sched checks + 8 taskmgr checks PASS; all `linux lx*` programs pass in one boot (lxargs standalone returns 99 by design, it is checked through lxexec); four native apps start together on the ISO (distinct pids/slots); Task Manager window rendered on the desktop (screenshots), End task dialog works. NOT proven: process isolation work (not started), SMP, real hardware.
- Test notes: `tests/vm_drive.py` scenarios assume other screen sizes/boot menu, they fail identically on v0.12.0 (3/8 on `multitask`); drive the ISO directly with `VM.move/btn` (dock icons at 800x600: Files 379, Notepad 430, Calc 482, Settings 533, y 556). Alt+Space did not open the launcher through QMP key injection.
- Next: UI to renice from Task Manager (needs an SVC op), process isolation checks (rlimits, per-process memory cap), then e1000/TCP-IP.

## v0.14.1 Task Manager redesign (2026-12-21)
- `user/taskmgr.c` rewritten to the reference screenshot: nav sidebar (Processes, Performance live; the other 7 items show "Not available yet"), 4 stat cards with 50-second sparklines, process table (Name/Status pill/CPU/Memory/Disk/Network/PID, 7 rows, sortable except Disk/Network), selected-process strip (CPU + heap sparklines, Open Files, Properties dialog), Run New Task dialog (whitelisted apps via SYS_LAUNCH), End Task dialog (unchanged kill policy).
- NEW real counters: `HW_DISK_READ_KIB`=24 (`io_disk_read_kib`, incremented in `ata_read` only, `ata_write` untouched) and `HW_NET_BYTES_KIB`=25 (`io_net_*_bytes` in e1000 send/recv). Task Manager derives rates from 1 s deltas. Disk card = system READ throughput; no write counter exists.
- Per-process Disk/Network show "-" (no per-process I/O accounting). Memory column = heap (brk) only, as before.
- `gui_app_window_create` cap raised 780x440 -> 900x560 (canvas = w*h*4 from the 4 MiB kernel heap: taskmgr canvas is 1.97 MB). RISK: with several apps open `win_create` may fail on heap exhaustion; not tested. Needs a screen of at least 1024x768.
- Proven: `gcc` compile of ata/e1000/hw/gui/taskmgr (no warnings), `make build/user/taskmgr.bin` links. Layout checked in a HOST PREVIEW (taskmgr.c compiled against a shim, rendered with Inter via PIL; widths differ slightly from the kernel font). NOT proven: boot, real window, Rust saar_tm bridge (no cargo here), `tools/run_host_tests.sh`, heap pressure with multiple windows.

## v0.15.1 merge note (HexoShield v2)
- Base: SaarOS v0.15.0 Final. `linux-track-B/hosted/hexoshield/` replaced by hexoshield-antivirus-main (HexoShield crate): new `update.rs` (signed-manifest ClamAV DB updater from SaarthakSood/hexosheild-db releases), larger `engine.rs`/`quar.rs`/`ui.rs`/`gfx.rs`, new `tests/update.rs`.
- C ABI unchanged (hexo_poll, hexo_ui_pump, hexo_ui_open); `hexo_poll` now also drives the updater. Host Makefile needs no change (wildcard picks up update.rs).
- Added: `hexoshield/cloudflare/`, `hexoshield/installer/` (Windows), `hexoshield/.github/workflows/`, `hexoshield/SECURITY.md`, `HACKATHON.md`.
- Python prototype replaced with `linux-track-B/tools/hexoshield-prototype/` (prototype_app from new repo).
- NOT BUILT here (no cargo in sandbox). Run: `cd linux-track-B/hosted && make hexo-test && make`.
- Open item: `kernel-track-A/src/elf_parser.c` absent since v0.14 (replaced by Rust `saar_elf`); `tests/elf_parser_test.c` still references it. Verify.

## Brave: wl_subcompositor (linux-track-B/hosted/wlhost.c)
- Without it Brave 1.101.68 opened, then crashed (`Check failed: subcompositor`) on first address-bar click. Added.
- Verified with real Brave on a headless harness (unprivileged user, no-new-privs, sandbox on): page load, typing, menu, new tab, close dialog.
- Hosted build was broken in v0.15 (undefined tm_svc / proc_kill): fixed by adding tm_bridge to Makefile SRC and proc_kill to hostproc.c. Desktop builds; Brave launched from the dock and loaded a page headless. Task Manager End Task in the hosted build is untested.
- Not verified: live ISO boot, internet browsing, clipboard, resize. Subsurfaces apply immediately (no sync caching) and take no input.

## 2026-12-25
- Integrated saaros_all_patches.patch (supersedes saaros_launcher_search.patch).
- Start menu redesign in kernel-track-A/src/gui.c: tile grid on empty query, result list when typing, open animation, mouse hover/click, SaarOS pill opens it.
- Known: `make store-ui-test` fails to link (`theme_light`), also before these changes.

## 2026-12-26
- Power options moved into the start menu (Sleep, Restart, Shut down, Check updates). Removed from dock and Quick Settings power page. Restart/Shut down need a second press.
- Track B: `systemctl` via polkit rule (rootfs-overlay/etc/polkit-1/rules.d), only on the installed system.
- Track A: restart and ACPI shutdown; sleep and update check not supported.
- Update check reads an https URL from /etc/saaros/update-url (plain-text version number). None is shipped yet.
- Applied saaros_batch3_patches.patch (warning cleanup). Fixed store-ui-test link (theme_light stub).
- ci_check.sh: 0 failed. `make TESTDISK=1 test` (QEMU): pass. Untested: real power actions, mouse, ISO build.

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
