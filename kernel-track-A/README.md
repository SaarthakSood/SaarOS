> **v8.12**: see RELEASE_v8_12.md, SAAROS_ARCHITECTURE_v8_12.md, SAAROS_HARDWARE_STATUS_v8_12.md. Run `./tools/run_all_tests.sh`.

# SaarOS v0.8.11 — x86_64 (64-bit) hobby kernel (C + GAS)

Uses a Multiboot 1 32-bit entry stub that switches the CPU into 64-bit long mode (`src/boot.S`). The project has a BIOS GRUB ISO build target for VM optical drives; ISO creation and hypervisor boot still require a local GRUB/xorriso toolchain and runtime check. See `X64_PORT.md` and [README_VM.md](README_VM.md).

## Build / run
Needs: `gcc` (x86_64), `ld`, `objcopy`, `make`, `python3`, `qemu-system-x86_64` (`pip install pillow` only if you add new wallpapers).
```
make          # -> build/kernel.elf
make run      # QEMU direct-kernel boot + serial on terminal
make iso      # GRUB/Multiboot 1 BIOS boot ISO (needs grub-mkrescue + xorriso)
make bootable # alias for make iso
make run-iso  # boots the ISO with a separate persistent IDE disk in QEMU
make test     # QEMU selftests, expects exit code 33
make host-fs-test # host-only filesystem regression suite
```
Windows: use WSL. macOS: needs an x86_64-elf cross toolchain (set CC/LD in Makefile). Wallpapers: drop images into `wallpapers/` and run `make` (Settings -> Wallpaper to pick).

## Layout
| File | Job |
|---|---|
| `src/boot.S` | Multiboot header, 32-bit stub: long-mode check, 4 GiB identity map (2 MiB pages), enter 64-bit, calls `kmain(magic, mbi)` |
| `src/isr.S` | 48 interrupt stubs, common handler, `gdt_flush`, `idt_load` |
| `src/gdt.c` | 64-bit GDT: 0x08/0x10 kernel, 0x1B/0x23 user, 0x28 TSS (rsp0 + IST1 for #DF) |
| `src/idt.c` | IDT, PIC remap (IRQ0-15 -> int 32-47), exception printer, `irq_install_handler` |
| `src/timer.c` | PIT 100 Hz, `timer_ticks`, `timer_sleep_ms` |
| `src/keyboard.c` | PS/2 set-1, shift + caps, 256-byte ring buffer, blocking `keyboard_getchar` |
| `src/pmm.c` | Bitmap physical frame allocator (4 KiB, up to 4 GiB) from Multiboot mmap |
| `src/paging.c` | Verifies long mode + the boot PML4; the VMM (`vmm.c`) adds 4 KiB pages at 512 GiB |
| `src/jpeg.c`, `src/wallpaper.c` | Baseline JPEG decoder + wallpaper list/selection (saved to `wall.cfg`) |
| `tools/mkwall.py`, `tools/mkwallS.py`, `wallpapers/`, `assets/wall/` | Wallpaper pipeline: originals -> 800x600 JPEGs -> embedded in the kernel |
| `src/appmgr.c`, `include/appmgr.h` | `.sapp` package header validation (FNV-1a checksum, not a signature), filename -> compatibility report, install/list/remove on SaarFS (`app-<name>.sapp`). Packages are stored, NOT executable yet. Shell: `appcheck`, `pkgcheck`, `pkginstall`, `pkglist`, `pkgrm` |
| `src/ctxmenu.c`, `include/ctxmenu.h` | Context-menu core: target model + declarative action registry ranking (pinned > most-used > most-recent > registry order). The action table lives in `gui.c` |
| `src/vfs.c`, `src/fs.c`, `user/files.c` | RAM + persistent SaarFS, nested folders, file manager, single-file ZIP creation; see [SAAROS_FILE_MANAGEMENT.md](SAAROS_FILE_MANAGEMENT.md) |
| `src/heap.c` | `kmalloc`/`kfree`: first-fit, split, coalesce, 16-byte aligned, 4 MiB |
| `src/vga.c`, `serial.c`, `kprintf.c` | Text console + COM1 mirror, `kprintf` (%d %u %x %p %c %s, width/0-pad) |
| `src/gfx.c`, `gui.c`, `mouse.c`, `pci.c`, `rtc.c` | Framebuffer graphics (anti-aliased Inter text, rounded rects, shadows), Aurora desktop + dock, PS/2 mouse, PCI scan, clock |
| `tools/mkfont.py`, `assets/` | Regenerates the embedded font (Inter, SIL OFL) |
| `src/shell.c` | Shell: help clear version echo mem heap uptime sleep selftest bp crash halt reboot |
| `src/selftest.c` | Boot with `-append selftest` -> runs tests, exits QEMU |

Memory map: 0-1 MiB reserved | kernel at 1 MiB (`linker.ld`) | heap = 4 MiB contiguous from PMM.
Rename OS: `OS_NAME` in `include/kernel.h`.

## Roadmap
1. **Memory:** bootstrap paging and 4 KiB VMM exist; improve isolation, page-fault recovery and per-process address spaces.
2. **Processes:** add a real scheduler and context switching; current process support is still limited.
3. **Storage:** ATA PIO + SaarFS are active; v8.11 adds nested directories and file-manager folder operations. Journaling, recovery and modern storage drivers remain future work.
4. **Applications:** add a real ELF loader/package runtime; `.exe`, `.elf` and other extensions can be stored as opaque files but are not executed by the file manager.
5. **Connectivity:** add a tested NIC driver and network stack before Wi-Fi, Bluetooth and Quick Share support.
6. **Hardware/firmware:** UEFI boot, broader graphics adapters, USB, audio and power-management drivers remain future work.
7. **VM boot:** the BIOS GRUB ISO build target is added in v8.11. Actual ISO generation and VirtualBox/VMware boot are not verified in this build environment.

See [DESKTOP_ROADMAP.md](DESKTOP_ROADMAP.md) for the graphical desktop architecture and visual direction.


VM boot instructions and hardware limits: [README_VM.md](README_VM.md) and [SAAROS_HARDWARE_STATUS_v8_11.md](SAAROS_HARDWARE_STATUS_v8_11.md).
