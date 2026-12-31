# SaarOS v8.5 (x86_64) — status vs. the Native Porting Roadmap

**v8.5: v8.3 + app-package metadata/lifecycle (`appmgr`) + context-menu registry. `make test` was run under QEMU 8.2 for this pass: PASS (0 failed) + persistence PASS; desktop right-click menu verified by screenshots (mouse + keyboard). Everything not listed in the matrix below is still unrun/undone.** v8.3: 64-bit long-mode port + wallpaper system. Build: clean (0 warnings). Runtime: NOT run (no QEMU in the build sandbox) - run `make test`.** See `X64_PORT.md`. The table below still describes feature status; "32-bit" notes in it are historical.

v8 = v7 kernel (real C/x86) + the *ideas* from the AI Studio web-OS (Settings app with live metrics + power, file/VFS model, dock apps), implemented natively.
**Build: clean (`make`, 0 warnings). Runtime: NOT run — no QEMU in the build sandbox. Run `make test` on your machine first.**
The libc header (`user/libc.h`) *was* executed on the host: malloc/free/calloc/realloc, snprintf, strtok_r, memmove, FILE (fopen/fread/fwrite/fseek/ftell/fclose) all pass.

| Roadmap item | v8 |
|---|---|
| 1.1 malloc/calloc/realloc/free over sbrk | DONE (`user/libc.h`, SYS_SBRK, heap = user window 0x840000..0xBF0000) |
| 1.1 mmap/munmap/mprotect | DONE, untested (`src/vmm.c`, syscalls 21-23, region 0x40000000..0x7FFFFFFF, 32 VMAs) |
| 1.1 FILE, snprintf/vsnprintf, memmove, strtok_r | DONE |
| 1.2 VFS (open/close/read/write/readdir/finddir) | DONE (`src/vfs.c`, backends: ramdisk `ram/…` + SaarFS) |
| 1.2 fd table, 0/1/2 std streams | DONE (single table: one process at a time) |
| 1.2 FAT32/EXT2 | NOT DONE (SaarFS only) |
| 2.1 preemptive scheduler, PCB, pthreads, IPC | NOT DONE |
| 2.2 demand paging (#PF reads CR2, maps on first touch) | DONE, untested (`vmm_handle_fault`, hooked first in `idt.c`) |
| 2.2 TSS esp0 per switch, COW | NOT DONE (esp0 is static: only one process exists; COW needs per-process page directories) |
| 3.1 centered dock, rounded corners, shadows, alpha blur-ish | already in v7 (Aurora). Settings icon added |
| 3.1 quick-settings flyout | NOT DONE (Settings app instead) |
| 3.2 snap layouts (hover maximize button -> halves/2x2 popup; Super|Alt+arrows) | DONE, untested (`gui.c`) |
| 3.2 Saar Launcher (Alt+Space: apps, windows, file search, calculations) | DONE, untested; calc parser host-tested |
| 3.2 virtual desktops (4; Ctrl+Super|Alt+Left/Right; clickable pills in the top bar) | DONE, untested |
| 4.1 SYS_HW: shutdown (outw 0x604), reboot, CPU %, memory gauge, mouse speed, sleep | DONE (`src/hw.c`, `user/settings.c`) |
| 4.1 resolution switch, gamma, volume (AC97), keyboard repeat, PID kill manager | NOT DONE |
| 5 E1000/RTL8139, lwIP, sockets, TLS, pkg manager | NOT DONE (`pci.c` can already enumerate devices) |
| 6 NetSurf/Dillo, Chromium/CEF, LibreOffice | NOT DONE — see notes |

## Honest notes
* Chromium/CEF and LibreOffice need a 64-bit kernel with threads, mmap, dynamic linking, a complete POSIX libc (musl) and a GPU/software-GL stack. That is years of work, not a feature; NetSurf is the realistic first browser.
* Correct build order from here: 4 KiB VMM -> ELF loader -> scheduler/processes -> E1000 + lwIP -> NetSurf.
* v8.1: 4 KiB VMM + demand paging + mmap/munmap/mprotect added (10 more selftest checks incl. user program `vmtest`). Limits: one shared address space, mappings die with the program, RAM above 1 GiB is reserved (not used) because that range is now VMM space.
* VFS logic was host-tested with ASan/UBSan (19 checks pass); libc header host-tested. Kernel boot paths are not.
* New selftests: 26 VFS/hw/libc/vmm checks in `src/selftest.c` (written, compiled, never executed yet).
