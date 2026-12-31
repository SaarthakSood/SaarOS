## v0.9.0 (release candidate)
Version bump 0.8.13 -> 0.9.0, ISO `saaros_v0_9_0.iso`, GRUB menu (3 s, normal + selftest), `make release` (ISO + sha256), `make test-net` (DHCP+DNS+TCP echo, `tests/echo_server.py`, kernel arg `nettcp`), net.c warning fixed. See RELEASE_v0_9_0.md for verified list and limits. Next gate: run `files`/`multitask` scenarios at 1280x800, real-hardware boot, DNS check.

---
## v24 - Network stack (ARP + IPv4 + UDP + DHCP + DNS + TCP) + Dirty-rect compositor + USB MSC + ACPI + AC97 + Track B build fix
- **Network stack** (`include/net.h`, `src/net.c`, `tests/net_test.c`): 16-entry LRU ARP cache + request/reply, IPv4 send/recv + gateway routing + ICMP echo reply, 4-socket UDP ring queue + checksums, RFC 2131 DHCP client (DISCOVER -> OFFER -> REQUEST -> ACK, NAK rejection), DNS A-record client (UDP port 53, pointer-compressed replies), and TCP client (`net_tcp_connect/send/recv/close`, 3-way handshake, checksums, ring RX, FIN close). Wired to `e1000` in `net_init()`, `nettest` cmdline (`src/kernel.c`), and `dhcp` shell command (`src/shell.c`). Host test `tests/net_test.c` (20 checks + 20k fuzzed frames under ASan/UBSan) PASS.
- **Dirty-rectangle compositor** (`src/gfx.c`, `src/gui.c`, `include/kernel.h`, `tests/compositor_damage_test.c`): added `gfx_flip_dirty(const dirty_t *)` (preserves `CONFIG_GFX_DELTA_FLIP` shadow-buffer span diff inside dirty rects) and `gui_invalidate_rect()` tracking cursor, dock, topbar/clock, window move/resize/open/close/z-order, overlays, notifications, and full-screen invalidation on wallpaper/mode changes; idle frames with empty damage skip draw+flip. Host damage test (`tests/compositor_damage_test.c`, 200 randomized multi-rect frames under ASan/LSan/UBSan) PASS (0 omitted pixels; fixed `gfx_close` HOSTED `back` leak).
- **USB Mass Storage (read-only)** (`include/usb_bot.h`, `src/usb_bot.c`, `src/xhci.c`, `src/rodisk.c`, `tests/usb_msc_test.c`): extended xHCI with Bulk-IN/Bulk-OUT endpoints and Bulk-Only Transport + read-only SCSI (`INQUIRY`, `TEST UNIT READY`, `READ CAPACITY(10)`, `READ(10)`, no write command) without touching HID keyboard/mouse; wired into `rodisk.c` (`ro/usb1`, etc.). Host test `tests/usb_msc_test.c` (11 checks under ASan/UBSan) PASS.
- **ACPI + AC'97 Audio** (`include/acpi.h`, `src/acpi.c`, `include/audio.h`, `src/audio.c`, `src/hw.c`, `src/shell.c`, `tests/acpi_test.c`): RSDP 1.0/2.0 + RSDT/XSDT + FADT + MADT discovery and checksum validation, `acpi_poweroff()` in `HW_SHUTDOWN`, honest `acpi_battery_percent() == -1` (no EC/AML battery driver yet); Intel AC'97 PCI driver (`audio_init`, `audio_set_volume`, `audio_play_pcm`, `audio_beep`); `acpi` and `beep` shell commands. Host test `tests/acpi_test.c` (7 checks under ASan/UBSan) PASS.
- **Track B + host-test fixes**: fixed `linux-track-B/hosted/host.c` (`<string.h>`) + `include/kernel.h` (`#ifdef HOSTED` string guard for glibc C23 `_Generic`), linked `dirty_rect.c` in `hosted/Makefile`, and added `-O2` to `kernel-track-A/Makefile` `test-host` so `fat_ro_test` finishes in ~8 s instead of timing out.
- **Verified (no QEMU installed in sandbox)**: Track A `make -j4`, `make host-fs-test` (22/22), `make host-vfs-zip` (37/37), `make test-host` (10 suites, 0 failures); Track B `make -j4`, `make disks-test`, `make tpad-test`, `make loop-check-test`, `SAAROS_SELFTEST=1`, `SAAROS_HEADLESS=20` all PASS.
- **Not run (needs QEMU/hardware)**: `make test`, `make test-e1000`, `make gbench`, `make test-usb`, `linux3`/`multitask` regressions, AC'97 QEMU playback, dynamic ELF/TLS/browser ABI. Next gate: run `make test`, `make test-e1000`, `make gbench`, and USB MSC/AC'97 checks in QEMU.

---
## v23 - e1000 NIC driver
`src/e1000.c`, API in kernel.h (`e1000_init/send/recv/mac/link_up/shutdown/selftest`). Cmdline `nettest` runs ARP test, `make test-e1000` PASS (QEMU user-net). No IP stack yet. Next gate: ARP cache + IPv4 + UDP + DHCP.

---
# HANDOFF (paste this + the zip to any AI)

## v8.13 (LATEST) - Linux compatibility stage 1 (toward Brave/Opera/Chromium)
Read `LINUX_COMPAT.md` first (what works, limits, ordered road to a browser). Code: `src/linux.c` (ELF64 loader + Linux syscalls), `syscall_entry` in `src/isr.S`, `src/lxbins.S`, tests `lx/*.c`, checks in `src/selftest.c` (14 `linux:` lines).
* Shell: `linux <name|file>` runs a static x86-64 Linux ELF; `lxsys` lists syscalls the last run needed but SaarOS lacks (use it to decide what to implement next).
* Native apps unchanged (`int 0x80`). Linux processes use the `SYSCALL` instruction (int_no 129 inside the kernel).
* Static ELF only, linked at 0x800000 (`-Wl,-Ttext-segment=0x800000 -static`), one process/thread, no signals/sockets. Browsers are NOT running; the next gate is stage 2 (process model, per-process page tables).
* ISO: `make iso` -> `build/saaros_v8_13.iso`. Verified with `./tools/run_all_tests.sh`.

---
## v8.12 (LATEST) - Boot Validation & Reliability
Read `RELEASE_v8_12.md` (bugs, limits, next milestone), `SAAROS_ARCHITECTURE_v8_12.md`, `SAAROS_HARDWARE_STATUS_v8_12.md`.
* Everything is verified with `./tools/run_all_tests.sh` (needs qemu-system-x86, grub-pc-bin, xorriso, python3-pil). Last run: 291 pass lines, 0 fail, 0 build warnings.
* Targets: `make host-fs-test host-stress host-vfs-zip test vm-test check`; ISO: `make iso` -> `build/saaros_v8_12.iso`.
* SaarFS format is UNCHANGED (v8.11 images mount; golden image `tests/golden/saarfs_v8_11.img` was written by the real v8.11 fs.c). Never change the on-disk layout without a migration + the compat test.
* Hard rules learned: one table entry = one sector write; new data goes to a new extent before the entry switches; never format a disk that holds SaarFS; do not claim VirtualBox/real-hardware support until run.
* New kernel APIs: `fs_check fs_info fs_copy fs_read_at fs_wopen/wwrite/wclose fs_last_error fs_strerror`, `vfs_copy vfs_move vfs_remove_tree vfs_tree_stat vfs_read_at vfs_wopen/wwrite/wclose vfs_last_error`, `zip_create zip_extract`; syscall `SYS_DIR` ops 4-13 (see syscall.c comment, user/lib.h wrappers).
* Crash tests: kernel cmdline `crashtest=pf|gp|ud|div|df|so`. GUI idle skip: `gui_mark_dirty()` must be called by anything that changes pixels outside a syscall.
* Open: VirtualBox test, SaarFS v2, replace-on-paste, dirty rectangles, VBE/GOP video for non-std-vga adapters.

---
(older notes follow; the "Rules for the AI continuing this" below still apply)

Project: SaarOS, x86 OS (now 64-bit, see v8.3 below) from scratch by Saarthak (CSE student, knows C basics, Python).
State: kernel foundation builds cleanly. Bootstrap paging has been added, but runtime self-tests have NOT been rerun because QEMU is unavailable in the current environment.
Done: boot, GDT, IDT/PIC, exceptions, PIT timer, PS/2 keyboard, VGA+serial, kprintf, PMM, heap, shell, selftest.
Next: full 4 KiB VMM/page faults -> scheduler -> user mode + syscalls -> disk/FS -> ELF loader -> framebuffer/compositor/desktop (see README and DESKTOP_ROADMAP).

Rules for the AI continuing this:
- Smallest correct change. Do not touch unrelated code. No refactors unless asked.
- Keep it building with zero warnings (`-Wall -Wextra`). Run `make test` after changes. Do not claim runtime tests passed unless QEMU actually ran.
- Add a CHECK(...) to `src/selftest.c` for each new subsystem.
- Reply concise, no filler. Explain only if asked.
- Conventions: freestanding C (gnu11), AT&T asm, `kernel.h` holds all prototypes, one subsystem per .c file, drivers register via `irq_install_handler`.
- Gotchas: -fno-tree-loop-distribute-patterns is needed (else our memcpy recurses); no 64-bit division (no libgcc); int 3 is deliberately non-fatal.

## Update 2026-11-10
- Verified on QEMU: multiboot header OK (offset 0x1000), paging_init() now called in kmain, `make test` 12/12 PASS.
- PMM: only frames from pmm_alloc_* can be freed (`owned` bitmap); reserved/hole/double frees are refused.
- irq_install_handler: panics on irq outside 0-15 or null handler.
- NOT in code (ignore any claim otherwise): shell history, cpuinfo command, real VMM, user mode, filesystem.
- Rule: a feature counts as done only if `make test` passes. Next: VMM (4 KiB map/unmap + page-fault handler).

## Update 2026-11-10 (UI step 1)
- Added: `pci.c`, `gfx.c` (Bochs/QEMU/VirtualBox VBE 800x600x32 linear framebuffer, back buffer, 8x16 font read from VGA font RAM), `gui.c` (desktop demo: gradient, 2 windows, taskbar, live clock), shell `gui` command, `ksnprintf`, `system_reset()`.
- Tested: `make test` has 2 gfx checks (flip reaches hardware, glyph drawn); screenshot of the desktop verified.
- Known limit: leaving VBE does not reliably restore text mode in QEMU, so exiting the demo restarts the machine.
- Only works on QEMU std-vga / VirtualBox VBoxVGA. Real laptops need UEFI GOP/VESA via the bootloader (later).
- UI next: PS/2 mouse + cursor, window manager (drag, focus, z-order), widgets, shell running inside a GUI terminal window.

## Update 2026-11-10 (UI step 2: mouse + window manager)
- Added `mouse.c` (PS/2 mouse, IRQ12, 3-byte packet decoder; late 0xFA ACK ignored) and an interactive `gui.c`:
  cursor sprite, drag windows by title bar, click to focus/raise, close button, taskbar buttons reopen windows.
- `make test`: 17/17 PASS (3 new mouse checks). Drag verified with QEMU `mouse_move`/`mouse_button` + screenshot.
- UI next: buttons/text-box widgets, shell inside a GUI terminal window (keyboard input to focused window), then dirty-rect redraw (currently full redraw each frame).

## Update 2026-11-10 (USER MODE + SYSTEM CALLS) v0.2.0
- Ring 3 works: GDT user segments (0x1B/0x23) + TSS (0x28), user window = 4 MiB at 0x00800000 (only region with the U/S bit; reserved in PMM).
- `int 0x80` syscalls (eax=number, ebx/ecx/edx args): 0 exit, 1 write, 2 ticks, 3 sleep_ms. User pointers are validated (`syscall.c`).
- Ring-3 faults kill the process, not the kernel (exit code 0xDEAD0000|int_no). `enter_user`/`leave_user` in `isr.S`.
- User programs are C files in `user/*.c` (use `user/lib.h`), built to flat binaries linked at 0x00800000 and embedded via `src/userbins.S`.
  To add a program: add `user/x.c`, append to USER_PROGS in Makefile, `PROG x` in userbins.S, entry in `progs[]` in usermode.c.
- Shell: `progs`, `run <name>`. `make test` = 22/22 PASS (user-mode checks include #GP, page fault, bad syscall pointer).
- Limits: one process at a time, no scheduler, no filesystem (programs are embedded, not loaded from disk), no keyboard/screen syscalls yet.
- Next: more syscalls (read key, draw pixels/rect, window API) -> Notepad and Calculator as user programs -> disk driver + filesystem -> load apps from disk (app format .sapp) = "install apps".

## Update 2026-11-10 (APPS + DISK) v0.2.0
- GUI apps run as ring-3 programs inside the desktop: syscalls 4 WIN_CREATE, 5 FILL_RECT, 6 DRAW_TEXT (scaled font), 7 GET_EVENT (blocking renders desktop frames), 9/10/11 FILE_WRITE/READ/LIST.
  ABI now uses eax + ebx ecx edx esi edi. Apps draw into a kernel-owned canvas; the kernel composites it (`gfx_target`, `gfx_blit`).
- Apps: `user/calc.c` (Calculator), `user/notepad.c` (Notepad: New/Save/Open "notes.txt"), `user/wintest.c` (selftest helper). Launch from the desktop taskbar (`gui` command).
- Storage: `ata.c` (IDE PIO, primary master) + `fs.c` SaarFS (flat, contiguous files, 64 files, 31-char names). Shell: `disk`, `format yes`, `ls`, `cat`, `write`, `rm`.
- `make run` creates/uses disk.img. `make test` boots twice on a fresh disk (second boot proves persistence): all PASS.
- Verified by screenshots + disk image inspection: docs/*.png.
- Limits: one app at a time; no arrow keys (keyboard driver ignores 0xE0 keys); apps are still embedded in the kernel image, not loaded from disk.
- NEXT (install apps): app file format `.sapp` (flat binary + small header), `fs` stores them, `run`/taskbar load from disk into the user window, `install` command/app. Then: shell inside a GUI terminal window, arrow keys, multiple processes + scheduler.

## Update 2026-11-10 (MODERN UI "Aurora") v0.2.0
- Why: old UI (8x16 bitmap font, sharp rectangles) looked 1970s. Now: anti-aliased Inter text, rounded windows, soft shadows, translucent floating dock with icons + hover tooltips, pre-rendered wallpaper, top bar with real clock (CMOS RTC; QEMU shows UTC).
- Fonts: `tools/mkfont.py` rasterises Inter (SIL OFL, see assets/LICENSE-Inter.txt) into `assets/font.bin` + `src/font_metrics.c` (committed; Pillow only needed to regenerate). Faces: 0 Regular14, 1 SemiBold14, 2 Regular22, 3 Light38. Latin-1 extras: ± × ÷ · (use "\xB1" "\xD7" "\xF7" "\xB7").
- gfx.c: gfx_text_aa / gfx_text_width(8), gfx_rrect (AA rounded rect, per-corner mask, alpha), gfx_shadow, gfx_blit_round_bottom, gfx_copy_to_back, gfx_blend. Old 8x16 font (gfx_text) remains for debug.
- New syscalls: 8 TEXT_WIDTH (1/8 px), 12 FILL_ROUND (edi = radius<<24 | rgb); 6 DRAW_TEXT now takes a font face (0..3). New event EV_MOUSE_MOVE (hover).
- Apps redesigned: Calculator (rounded buttons, hover/pressed states, large display), Notepad (proportional text, word wrap, toolbar, status bar). Screenshots in docs/.
- Dock: power(restart), System, About | Notepad, Calculator. Windows: only close button is functional (no fake minimise/maximise).
- Tips for UI work: keep the theme colours in one place (gui.c top, calc.c/notepad.c top); drawing happens only inside syscalls so frames never tear.

## Update v8 (merge session)
- Added: `src/vfs.c` (fd table, ram/ + SaarFS), `src/hw.c` (SYS_HW 19), syscalls 13-20 (open close read writefd lseek sbrk hw readdir), `user/libc.h` (malloc, snprintf, strtok_r, FILE; opt in with `#define SAAR_USE_LIBC` before lib.h), apps `settings` (dock gear icon) and `libctest` (exit 77 = pass), CPU-usage accounting in timer.c, mouse sensitivity.
- Builds with 0 warnings. QEMU was NOT available: new selftests are unrun. Run `make test` and fix what fails before building on it.
- Gotcha: userland has no libgcc -> no 64-bit division in user programs.
- See V8_STATUS.md for the roadmap matrix. Next: 4 KiB VMM -> ELF loader -> scheduler.

## Update v8.1 (VMM)
- Added `src/vmm.c`: 4 KiB pages in 0x40000000..0x7FFFFFFF (PDEs there are cleared in `vmm_init`, called after `paging_init`), lazy VMAs, `vmm_handle_fault` (called first for int 14 in idt.c), mmap/munmap/mprotect syscalls 21-23, `user_range_ok` also accepts mapped VMM ranges, `vmm_reset_user()` on program start/exit.
- New program `vmtest` (expects exit 0xDEAD000E). Build: 0 warnings. NOT run on QEMU yet.
- Next: 64-bit long-mode port (needs new boot stub + 4-level paging; vmm.c logic carries over), ELF loader, per-process page directories + scheduler (enables COW, TSS esp0 switching).

## Update v8.2 (Win11-style window management)
- keyboard.c now tracks Ctrl/Alt/Super and extended keys. Codes >= 0x80 (see kernel.h KEY_*/HK_*): arrows go to apps; Super|Alt+arrows = snap hotkeys; Alt+Space = launcher; Ctrl+Super|Alt+Left/Right = desktop switch (Alt is the fallback because hosts often swallow the Windows key).
- gui.c: snap layouts popup on the maximize button (6 zones), per-window `desk`, 4 virtual desktops, Saar Launcher. App windows (kind 2) have a fixed canvas, so snapping only moves them; System/About windows resize.
- Build clean, NOT run on QEMU.

## Update v8.3 (64-bit long mode + wallpapers) - READ X64_PORT.md
- The kernel and user programs are now x86_64. Boot: `boot.S` (32-bit stub) -> long mode -> `kmain`. Build: ELF64 -> `objcopy -O elf32-i386` wrapper (QEMU multiboot refuses ELF64). Run with `qemu-system-x86_64`.
- regs_t is the 64-bit frame (r15..rax, int_no, err, rip, cs, rflags, rsp, ss). Syscall ABI via `int 0x80`: rax = number, rbx rcx rdx rsi rdi = args, result in rax. User pointers are 64-bit; user window is still 0x00800000 (4 MiB).
- VMM: real 4-level walk, region 0x8000000000..0xFFFFFFFFFF (PML4 slot 1); RAM below 4 GiB is all usable now (the old 1 GiB hole is gone). PMM still only manages frames < 4 GiB.
- Wallpapers: Settings -> Wallpaper (syscall 24). 0 = Aurora, 1.. = embedded JPEGs. Add images to `wallpapers/` and run `make`.
- NOT RUN: no QEMU in the build sandbox. Boot stub disassembly was reviewed by hand; the JPEG decoder was host-tested against Pillow. Run `make test` first and fix what fails before building on it. 26+ new/changed selftests are unrun.
- Next: ELF loader, per-process PML4 + scheduler, E1000 + lwIP, NetSurf.

## Update v8.5 (alignment pass 2)
- QEMU WAS available: `make test` PASS (0 failed) + persist PASS; 0 build warnings. Desktop right-click menu checked via QEMU screenshots (mouse, Up/Down, Enter).
- New: `src/ctxmenu.c` (registry ranking), `appmgr_install_file/appmgr_list`, shell `pkginstall|pkglist|pkgrm`. Fixed: 23-char package name could not be stored (limit now 22); context-menu keyboard nav was overridden by a stationary pointer.
- Packages are stored but cannot run. Next in order: process model (PID/state/context/kstack) -> per-process page tables -> scheduler -> ELF64 loader. See SAAROS_FEATURE_ALIGNMENT_2026-11-11.md.

## Update v8.7 ("Ember" UI + 4 wallpapers)
- Wallpapers: 4 new images added to `wallpapers/` (crimson hibiscus, golden hibiscus, red eclipse waves, red hibiscus smoke) -> `tools/mkwall.py` -> 10 embedded JPEGs (+ built-in Aurora). Settings -> Wallpaper cycles all 11.
- UI redesign (replaces the blue/navy "Aurora" look): near-black neutrals, ONE accent colour that follows the wallpaper (`derive_accent` in gui.c: dominant hue of the vivid pixels), frosted-glass dock / top bar / launcher / context menu / snap popup (blurred wallpaper copy `wall_blur`, sampled by `gfx_glass`), gradient glossy dock icons with lift + glow on hover, accent halo + hairline border on the focused window, real close/maximize glyphs, vignette + dark bands in `post_wall` for legibility, desktop clock + date widget (`rtc_date` added).
- New gfx.c primitives: `gfx_glass`, `gfx_box_blur`, `gfx_rrect_grad`, `gfx_rrect_ring`, `gfx_glow`, `gfx_line` (all declared in kernel.h).
- New syscall op `HW_ACCENT` (13): arg 0 accent, 1 text-on-accent, 2 light accent. Calculator, Notepad and Settings read it (`tcol()`), so apps match the desktop; their neutrals were moved to the same palette.
- Memory: +2 screen-sized buffers (blur + scratch, ~1.9 MiB each). If they cannot be allocated, panels fall back to plain translucency.
- Build: 0 warnings. Frames were checked by rendering the real gui.c/gfx.c on the host (screenshots in docs/ember_*.png). QEMU was NOT available: no `make test` run and no new CHECKs yet (testing comes after the feature pass). Run `make test` first.

## Display + wallpaper pass (v8.8 -> docx "Display & Kernel Performance")
- The docx assumed Limine; this kernel boots via Multiboot and drives the Bochs/QEMU VBE (BGA) adapter directly, so "fb_info from the bootloader" = `gfx_init(w,h)` + readback.
- Desktop size is now runtime (`scr_w/scr_h` in gui.c). Default 1280x720 (`include/config.h` GFX_DEF_W/H); `gfx_init_best()` falls back 1024x768 -> 800x600; cmdline `res=1920x1080` overrides. `gfx_init` checks VRAM size and reads the mode back.
- Wallpapers: assets/wall/*.jpg keep native aspect (<=1920x1080, `tools/mkwall.py`); `wallpaper.c` decodes at native size and maps to the screen: Fill (crop), Fit (letterbox), Stretch. Mode + index saved in wall.cfg (2 bytes; old 1-byte files still load). Settings > Personalization > "Picture fit".
- `config.h`: CONFIG_PERF (TSC counters, `[perf]` serial lines at desktop exit and selftest end), CONFIG_GFX_FAST_BLIT (rep movsq flip). Set 0 to roll back.
- Not done (nothing to optimise / too risky without hardware): scheduler/context-switch work (no scheduler exists), syscall/sysret (int 0x80 today), dirty-rect flip (gui redraws the full frame), slab allocator.
- Tests: `make test` (adds mode, scaler and 1920x1080 wallpaper checks). Needs qemu-system-x86_64.


## Update v8.11 (folders, file manager and VM ISO)
- Preserved the existing x86-64 kernel, user-mode app ABI, VFS and SaarFS entry layout. Directory metadata uses `pad[0]` (`DIRR`) in previously unused entry bytes; existing regular-file records remain marked by zero padding. Nested paths are stored in the existing 31-byte path field.
- Added path-aware `fs_stat/fs_mkdir/fs_rmdir/fs_readdir`, VFS equivalents, and syscall 31 (`SYS_DIR`). The File Manager now navigates Disk/RAM subfolders, creates folders, renames empty folders, protects non-empty folders from removal, and supports generic extension-based byte storage.
- Added single-file ZIP creation (standard ZIP STORE method, no compression). It does not yet support directory/multi-file archives or extraction. Extensions such as `.exe`, `.docx`, `.xlsx`, `.pdf` and `.png` are stored/classified, not executed or viewed unless a real runtime/viewer exists.
- Fixed VFS `O_TRUNC` so existing files can be safely replaced. Added selftests for nested RAM/disk directories, listing, non-empty protection, generic `.xls`/`.exe` storage and truncating an existing file.
- Added `make iso` / `make bootable` and `make run-iso`; GRUB config uses Multiboot 1 and BIOS boot. VM guide: `README_VM.md`. This is not UEFI/Secure Boot. Attach the SaarFS data disk as IDE primary master. Added `make host-fs-test` for host-only VFS/SaarFS regression checks.
- Network page now explicitly says Quick Share is unavailable until real Wi-Fi/Bluetooth drivers and transfer services exist. Wi-Fi/Bluetooth remain honestly reported unsupported/no-driver; the `uitest-net` backend is simulation only. See `SAAROS_HARDWARE_STATUS_v8_11.md`.
- Verification: clean `make -j2` succeeds with no warnings; `make host-fs-test` passes 22/22 checks; Multiboot v1 header is at offset 4096 with a valid checksum; architecture graph rebuilt (715 nodes, 1799 edges, 581 functions, 0 parse errors). QEMU and GRUB/xorriso tools are absent in this environment; `apt-get update` timed out. Therefore QEMU selftests (`make test`), actual ISO creation, and VM boot/screenshot validation remain unverified here. Do not treat the ISO target as a tested binary until built and booted on a machine with GRUB PC tools + xorriso.


## 2026-11-19 Linux compat stage 2 (process model)
- New: src/proc.c, include/proc.h; vmm.c now has vm_space_t; linux.c has fork/execve/wait4/pipe/dup/kill; isr.S has switch_to + isr_return.
- Tests: `python3 tests/vm_drive.py linux2` (lx/lxfork lxexec lxargs lxpipe lxmulti). Full suite: `sh tools/run_all_tests.sh` -> results/test_results.txt.
- Need to build lx tests: musl-tools. Run tests: qemu-system-x86 grub-pc-bin xorriso python3-pil.
- Next: COW fork, big address space + MAP_FIXED, then threads/signals (see LINUX_COMPAT_PROGRESS.md).

- 2026-11-19 stage 2b: COW fork (pmm refs, PTE_COW, CR0.WP), MAP_FIXED/hints; lx/lxcow.c. Next: stage 2c (arbitrary image addresses, mremap, NX), then threads/signals.

## 2026-11-27 Dual-project note (read first)
- This kernel (Track A) now lives in one zip with linux-track-B/. Focus split 20% (this) / 80% (Track B).
- Safety: ata_write() returns false unless built with TESTDISK=1 AND hypervisor AND an emulated IDE model (src/ata.c SAFETY LOCK; tests/ata_safety_test.c). Never weaken.
- Track A next steps (small, in order): (1) UEFI/GOP framebuffer boot path, (2) AHCI read-only driver, (3) continue linux.c compat so Ubuntu binaries can run, enabling the future "swap Linux kernel for SaarOS kernel under the same desktop" merge.

## 2026-11-30 Track A: AHCI (SATA) read-only driver (src/ahci.c)
- Why: real PCs use AHCI; the legacy IDE ports (0x1F0) cannot see their disk. ata_init() tries IDE first, then AHCI.
- READ-ONLY by design: ahci has no write path and ata_write() returns false when AHCI is in use (never modify a real disk).
- Details: PCI class 01/06/01, BAR5 (ABAR must be below 4 GiB; 64-bit BAR above 4 GiB is refused), ABAR 2 MiB page marked PWT|PCD via paging_mark_uncached(), polling, one port, one command slot, 64 KiB bounce buffer, IDENTIFY + READ DMA EXT, LBA48 capacity clipped to 32 bits.
- Test: `make test-ahci` (boot 1 writes via IDE, boot 2 re-attaches the same image as an AHCI disk via ich9-ahci and reads the file back). Verified in QEMU only. NOT tested on real hardware (cache attributes, real controllers, hot-plug, port multipliers, NVMe-only machines have no AHCI at all).
- Track A next: UEFI/GOP boot (multiboot2/EFI stub), NVMe read-only driver, USB (xHCI) keyboard/mouse, then the linux.c compat for Ubuntu binaries.


## v12 notes (this round)
- New: src/nvme.c, src/xhci.c, paging_map_mmio() (src/paging.c), 24/32 bpp GOP framebuffer (gfx.c), tools/mkfont8.py + assets/font8x16.bin (fallback font, UEFI has no VGA font), boot/grub/grub.cfg (gfxpayload list), tests/usb_keys.py.
- Make targets: test, test-ahci, test-nvme, test-uefi, test-usb. QEMU+OVMF+grub-efi+xorriso can be installed in the sandbox with `apt-get update` first.
- GRUB (EFI) hands us a 24 bpp framebuffer with pitch = width*3 on OVMF; the flip packs 0x00RRGGBB to B,G,R. Real GOP modes are untested.
- xHCI limits: no external hubs, no hot-plug, only HID boot keyboard/mouse, interrupts off (polled from the 100 Hz tick), BARs/DMA below what paging_map_mmio and pmm can reach.
- Next: real-hardware photos of `saaros-diag` / boot log first; then hubs, hot-plug, linux.c compat.

## v13 notes
- Done: host_disks.c (+ test), vfs.c `is_ro()` hooks (HOSTED only), HW_RODISK_COUNT/MOUNTED/MOUNT/UNMOUNT (MOUNT needs arg = index | 0x10000), svc_query kind 13 (rodisk info), services.c wrappers (Track A kernel returns none), Files opens `ro` / `ro/<disk>` from its launch argument.
- TODO next (in this order): (1) Settings > Storage card "Other disks (read-only)": rows with Mount/Unmount (hw_control(HW_RODISK_MOUNT, i|0x10000)) and Open (sys_launch files "ro/<dev>"); show only when HW_RODISK_COUNT > 0; free space is y=348..416 on the Storage page; (2) test with a real loop device ext4/vfat image in the container (mount needs root), (3) keyboard layouts, runtime resolution change, KMS verification in an ISO rebuild.
- Antigravity left unimplemented declarations in its own copy (gfx_resize, gui_resize, display modes, kbd layouts); they are NOT in this tree.

## v14 notes
- Done: Settings > Storage card "Other disks (read-only, never written)": shown only when HW_RODISK_COUNT > 0; 2 rows at a time (+ "More (n)" button), per row Mount/Unmount (hw_control HW_RODISK_MOUNT i|0x10000 / HW_RODISK_UNMOUNT) and Open (launches files with arg "ro/<dev>", enabled only when mounted); failure shows a yellow note. Code: kernel-track-A/user/settings.c (page_storage, act). When the card is shown, "Open Files" moves up to y=296.
- Verified: Track A kernel and hosted desktop both build without warnings in settings.c; headless desktop run and SAAROS_SELFTEST (6 crash tests) pass; make disks-test passes.
- NOT verified: the card was never rendered with a disk present (no mock hook; headless has no launch-app hook), and the real mount path was never run: host_disks.c excludes loop devices on purpose, so a loop-image test needs a test-only override. mkfs tools are missing in the sandbox.
- TODO next: (1) loop/real-partition mount test (test-only env override for loop devices), (2) keyboard layouts, (3) runtime resolution change, (4) KMS verification in an ISO rebuild, (5) Files sidebar entry for ro disks.

## v15 notes
- Keyboard layouts: src/kbd_layouts.c + include/kbd_layouts.h (US, UK, Dvorak, Colemak; drafted by Gemini, keypad * fix added). keyboard.c now calls kbd_map(); hw_control HW_KBD_LAYOUT_GET=18 / SET=19; Settings > Keyboard & Mouse has a layout button (cycles). Hosted hostin.c uses kbd_map too (evdev keycodes 1..57 == set-1 scancodes). Test: gcc -DKBD_LAYOUTS_NO_KERNEL_H -Iinclude -o /tmp/kbdt tests/kbd_layouts_test.c && /tmp/kbdt (17 checks pass).
- host_disks.c: test-only SAAROS_TEST_ALLOW_LOOP=1 override lets loop devices be listed/mounted (Grok's edit, reviewed). The real loop mount test was still NOT run (no mkfs.vfat/qemu in sandbox).
- Settings sidebar icons: assets/settings-icons/*.svg -> tools/mksettingsicons.py -> user/settings_icons.h (20x20 ARGB). New syscall SYS_BLIT=32 (x, y, (w<<16)|h max 64x64, ARGB pointer); user/lib.h blit_argb(); ui.h ui_sidebar_item_icon(). Settings sidebar width 188, shorter page names. The usb icon is generated but unused yet.
- Test hook (hosted headless): SAAROS_LAUNCH=<app> [SAAROS_LAUNCH_ARG=<page>] opens an app at frame 5.
- Not run: kernel `make test` (needs qemu-system-x86_64).

## v16 notes
- First REAL read-only mount test passed: `make loop-test` (linux-track-B/hosted, needs root) builds a 16 MB ext4 image (vfat if mkfs.vfat exists), attaches a loop device, mounts it through host_disks.c with SAAROS_TEST_ALLOW_LOOP=1, lists /, reads hello.txt, unmounts, cleans up. `make loop-check-test` = mock unit test (no root, 8 checks). Files: loop_check.c, loop_check_shim.h, loop_check_test.c, tools/loop_mount_test.sh (drafted by Gemini/Grok; fixed: host_ro_readdir returns 0 for an entry and -1 at the end, the drafts assumed >0 / 0; device now taken from $LOOP_DEV instead of hard-coded loop0).
- vfat path of the script is still untested here (no mkfs.vfat in the sandbox).

## v17 notes
- ELF64 parser: include/elf_parser.h, src/elf_parser.c (pure function over a buffer; drafted by Gemini/Grok). Review fix: the result struct is zero-initialised so unused segment slots never leak stack bytes. NOT wired into src/linux.c (its own callback-based loader with a 4 MiB user window); nothing in the kernel calls elf_parse yet.
- Tests: tests/elf_parser_test.c (25 rule checks + parsed-field check + 200000-image mutation fuzz under ASan/UBSan + /bin/true smoke), run all host tests with `make test-host` in kernel-track-A (kbd layouts + ELF; no QEMU needed).
- Known gaps in the parser: p_align / page alignment of vaddr and offset is not checked, and two segments that share one 4 KiB page are accepted (the loader must handle or reject that).

## v18 notes
- Dirty-rectangle set: include/dirty_rect.h, src/dirty_rect.c (dirty_clear/add/empty/count/get; max 16 rects, merge when union <= 1.25 x sum of areas, least-waste merge when full, collapse to full screen above 75 % exact union area). Drafted by Gemini/Grok. NOT wired into gui.c / gfx_flip yet: the compositor still redraws the whole frame; hooking it up (windows, cursor, panels report damage; gfx_flip copies only dirty rects) is the next step.
- Review: the draft test expected (2,2,10,10)+(8,8,10,10) to merge, but the union (256) exceeds 1.25 x 200, so by the stated rule they must stay separate; the test now checks both cases. Extra tests added: 75 % threshold, NULL / corrupt count, 100000 small-rectangle fuzz with periodic frame resets. `make test-host` runs kbd + ELF + dirty-rect tests (ASan/UBSan).

## v19 notes
- Read-only FAT16/FAT32 driver: include/fat_ro.h, src/fat_ro.c (fat_mount / fat_readdir / fat_stat / fat_read over a block callback; LFN, 8.3 with lowercase flags, case-insensitive paths, ".." rejected, never writes). Drafted by Gemini/Grok, reviewed and fixed. NOT wired into any VFS/Files yet; fat_readdir uses the host_ro_readdir convention (0 = entry, -1 = end), so it can later back "ro/<disk>/" in Track A.
- Fixes vs the draft: (1) fat_mount rejected every FAT32 volume with more than 65525 clusters (real sticks have 100k-millions): limit removed, now only the 0x0FFFFFF0 spec maximum; (2) a looping chain inside a file's first clusters was not detected (the loop guard compared against the whole-volume cluster count): chain walker now remembers the last 16 clusters + Brent's checkpoint + step limit; (3) directory listing re-walked the cluster chain for every slot: now a sequential cursor; (4) fat_read remembers where the previous read stopped in the chain (read-only volume), so sequential chunked reads are linear; (5) non-ASCII bytes of 8.3 names become '?'.
- Tests: tests/fat_ro_test.c, in `make test-host`: FAT16 + FAT32 images built in memory, LFN, cluster-boundary reads, sequential chunk reads, corrupt images, a 70000-cluster FAT32, and 60000 fuzzed volumes under ASan/UBSan with a runaway-read guard.
- Limits: names longer than 63 characters are truncated (fat_ent_t.name[64]); every read is one 512-byte sector at a time through the callback (fine for correctness, slow for big files: multi-sector reads for contiguous clusters would be the next optimisation); no FAT12, no exFAT, no writes.

## v20 notes (security / anti-annoyance round)
- See SECURITY.md for the full list of what was audited, fuzzed, fixed and NOT done.
- New: notification anti-spam in src/notify.c (3 per 10 s per app, duplicate drop 30 s, 5 entries per app, "System" exempt; notify_set_limits(false) used by the self-test flood check; two new self-test checks added in src/selftest.c, NOT run: they need QEMU). tests/notify_test.c (10 checks) and tests/fs_fuzz_test.c (20000 corrupted SaarFS disks) are in `make test-host`.
- Hosted build: -fstack-protector-strong -D_FORTIFY_SOURCE=2.
- The kernel has no NX/W^X, SMEP, SMAP, KASLR or stack canaries; not attempted blind.

## v21 notes (finishing round, done in one chat with a real toolchain: gcc + QEMU + mtools)
- v20 selftest verified in QEMU: `make test` -> SELFTEST OK, `make test-host` 0 failures (the two v20 notify checks were previously unrun).
- FAT driver is now WIRED (was: parts only). New src/rodisk.c (bare-metal only, `#ifndef HOSTED`): scans the SATA (AHCI) and NVMe disk for FAT16/FAT32 (whole-disk FAT, MBR primary + extended/logical, GPT), offers them as `ro/sda1`, `ro/sda5`, `ro/nva1`..., mounts only on explicit opt-in, read-only (no write command exists in ahci.c/nvme.c, fat_ro.c never writes). It implements the same host_rodisk_* / host_ro_* API that host_disks.c gives the hosted desktop, so vfs.c has NO #ifdef HOSTED around ro/ any more and Settings > Storage shows the card on bare metal too (hw.c got HW_RODISK_*).
- vfs.c path_ok: a space is allowed inside names under `ro/` only (SaarFS names still reject spaces). 31-byte path limit still applies, so ro names are short (sda1, nva2).
- Shell: `rodisk`, `rodisk mount N`, `rodisk umount N`, `lsro <path>`, `catro <path>`.
- Test: `make test-rodisk` builds an MBR (FAT16 + FAT32 + extended/logical FAT16) and a GPT (FAT32 ESP + FAT16 at entry 4) image with tools/mkrodisk.py (needs mkfs.vfat + mtools + python3) and boots QEMU 3 times: AHCI alone, AHCI beside an IDE system disk (rodisk inits AHCI itself), NVMe beside IDE. 16 checks each (opt-in, stat/read/readdir, nested dir, LFN with spaces, 100 KB read past the 64 KiB open limit, every write/create/mkdir/rename refused, ".." rejected, unmount). Registered in tools/run_all_tests.sh.
- Limits: only the one AHCI port / one NVMe namespace the drivers already handle (no USB sticks: xHCI has HID only, no mass storage); FAT12 and non-FAT (NTFS, ext4) volumes are not offered; names over 31 bytes are cut in directory listings.
- ELF parser WIRED: elf_validate() (split out of elf_parse; header+phdr bytes+true file length) is called by linux.c elf_prepare (program) and load_interp (dynamic loader) before anything is mapped. Overflowing vaddr+memsz is now rejected in the window check too. Selftest has 7 'linux loader:' checks (linux_elf_check hook); host test has 3 elf_validate checks. Empty PT_LOAD segments are skipped by the parser. Real static musl programs still run.
- RUN-TIME RESOLUTION SWITCH: gfx_set_mode(w,h) (gfx.c, Bochs/QEMU/VirtualBox adapter; allocates the new buffers first, programs the mode, and puts the old mode back if the adapter refuses) and gui_set_mode(w,h) (gui.c: new wallpaper buffers built before the old ones are freed, windows clamped back on screen, panels/launcher/menus closed, mouse bounds updated). hw.c: HW_DISPLAY_MODE_COUNT/AT/SET (only sizes from a fixed list: 800x600 .. 1920x1080, only if gfx_mode_possible). Settings > Display shows size buttons only when COUNT > 0 (never on UEFI/GOP: the firmware mode cannot be changed after boot, so no buttons there). Selftests: 5 gfx/gui checks + 1 hw check. user/lib.h got the 3 new HW_ ids.
