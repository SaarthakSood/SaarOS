# SaarOS x86_64 port (v8.3)

**Status: builds with 0 warnings. NOT booted - the build sandbox had no QEMU. Run `make test` and fix what fails.**
Verified without an emulator: all objects compile/link; the ELF32 wrapper has a valid multiboot header at file offset 0x1000;
the boot stub disassembly (`objdump -d -M i386 build/kernel64.elf`) was reviewed by hand; the JPEG decoder was host-tested against Pillow.

## Boot path
GRUB/QEMU (multiboot 1, 32-bit protected mode) -> `_start` in `src/boot.S`:
CPUID long-mode check (prints a message and halts if absent) -> zero 6 table pages -> PML4[0]->PDPT[0..3]->4 PDs
(2048 x 2 MiB pages = 4 GiB identity, P|W|PS) -> user bit only on the two 2 MiB pages of the ring-3 window (0x800000..0xBFFFFF)
-> CR4.PAE, EFER.LME, CR0.PG -> `lgdt` + far jump -> 64-bit `long_entry` -> `kmain(rdi=magic, rsi=mbi)`.
`gdt_init()` then installs the final GDT (kernel 0x08/0x10, user 0x1B/0x23, TSS 0x28 with rsp0 and IST1 for #DF).

## What changed vs 32-bit
| Area | Now |
|---|---|
| Build | `-m64 -mno-red-zone -mgeneral-regs-only -mcmodel=small`; ELF64 -> `objcopy -O elf32-i386` (QEMU multiboot only loads ELF32); `qemu-system-x86_64 -m 256` |
| Traps | `isr.S`: push/pop 15 GPRs, `iretq`; frame is 176 bytes so `rsp` stays 16-aligned for C; `regs_t` rewritten |
| Ring 3 | `enter_user`/`leave_user` use `iretq` with CS=0x1B (64-bit), TSS.rsp0 set per entry; user ABI `int 0x80`: rax=nr, rbx rcx rdx rsi rdi=args |
| Memory | boot identity map 4 GiB (PMM only hands out frames < 4 GiB); VMM = real 4-level walk at 512 GiB..1 TiB (PML4 slot 1), VMAs/demand paging/mmap/munmap/mprotect unchanged in behaviour |
| Heap | block header padded to 32 bytes (payload stays 16-aligned) |
| kprintf | `%p` = 16 hex digits, `l`/`ll`/`z` prefixes, printf-format checking enabled at compile time |
| User code | 64-bit; `lib.h` syscalls use `long`; `libc.h` printf has `%ld %lu %lx`, `%p` 64-bit; 64-bit division now works natively (128-bit still needs libgcc) |

## Known limits
- Only RAM below 4 GiB is used. Boot map is write-back everywhere (framebuffer/MMIO not marked uncached/WC).
- Still one process at a time, one shared address space (per-process PML4 + scheduler is the next step).
- QEMU std-vga / VirtualBox VBoxVGA only for the GUI (same as before).
- `-mgeneral-regs-only`: no SSE/FPU in kernel or user programs (no float/double).

## If it does not boot (triage order)
1. Black screen / reset loop right after the multiboot loader: triple fault in the boot stub -> run `qemu-system-x86_64 -kernel build/kernel.elf -d int,cpu_reset -no-reboot` and look at the last exception.
2. "no 64-bit mode" message: the VM CPU lacks long mode (use `-cpu qemu64` or `-cpu max`).
3. Boots, then #GP/#PF in a driver: check the first faulting `rip` with `addr2line -e build/kernel64.elf`.
4. Ring-3 programs die with 0xDEAD000D/E: check `build/user/*.elf` loaded at 0x800000 and the U/S bits on boot_pd[4], boot_pd[5].

## Wallpapers
`wallpapers/` (your originals, any size) -> `tools/mkwall.py` (Pillow; cover-crop to 800x600, baseline JPEG 4:4:4) -> `assets/wall/NN_name.jpg`
-> `tools/mkwallS.py` (stdlib) -> `build/walls.S` (.incbin + table) -> kernel. `src/jpeg.c` decodes on selection; `Settings -> Wallpaper < >`
switches live and saves the index to SaarFS file `wall.cfg` (needs a formatted disk). Index 0 is the built-in procedural Aurora.
Names come from file names (`wallpaper_mist_mountains_1794308022565.jpg` -> "Mist Mountains"). Without Pillow, `make` keeps the committed `assets/wall/*.jpg`.
