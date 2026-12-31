# Design note: natural ELF addresses (0x400000) / higher-half kernel
Status: decision needed, NOT implemented. Found while checking real binaries.

## Facts (checked in source and in the downloaded Ubuntu packages)
- Kernel is linked at 1 MiB and everything below 4 GiB is a 2 MiB-page identity map; kernel code touches physical frames through plain pointers (pmm frame number == pointer, see new_zero_frame/tbl in vmm.c). The kernel runs on the process CR3, so the kernel image must be mapped in every address space.
- A Linux process currently lives in a 4 MiB window at 0x800000 (USER_BASE) plus the mmap region at 512 GiB-1 TiB (VMM_BASE..VMM_END, real 4-level walk, per process).
- ET_DYN / PIE and ld.so (glibc ld-linux is ET_DYN) can be loaded at ANY base -> they fit the mmap region today. Modern Debian/Ubuntu/Alpine binaries, Chromium and Firefox are PIE.
- Ubuntu busybox-static is ET_EXEC linked at 0x410870 (needs 0x400000), same for most prebuilt static non-PIE tools. 0x400000 lies inside the kernel image.

## Options
A. Rebuild the few non-PIE tools we need from source with musl at -Ttext-segment=0x800000 (already how lx/*.c are built). Zero kernel risk. Busybox, links, NetSurf, curl are open source. Prebuilt Ubuntu ET_EXEC binaries cannot be used directly.
B. Move the kernel high (e.g. 0xFFFFFFFF80000000) + a separate direct map (0xFFFF800000000000) for physical memory, user space gets the whole low half. Correct and what Linux does, but every phys-frame-as-pointer cast in the kernel (pmm, vmm, heap, ata, gfx, usermode...) must change, plus boot stub and linker script. Large, high regression risk, weeks.
C. Link the kernel at a higher PHYSICAL address (e.g. 64 MiB) and enlarge the identity-mapped user window to cover 0x400000. Small change but needs >= 128 MiB RAM, wastes low RAM, and still keeps user addresses limited to the window.

## Recommendation
Do A now (it unblocks M2 dynamic linking, M3 busybox, M6 text browser with no kernel change). Postpone B until a real need appears; Chromium/Firefox are PIE and do not need 0x400000. Revisit B before M9 only if address-space pressure (huge PROT_NONE reservations in the identity-free region) shows up; the mmap region (512 GiB) already gives 512 GiB of user VA.
M2 plan: embed ld-linux + libc.so.6 + libm in a read-only initrd inside the kernel image (SaarFS limits 31-byte paths / 64 KiB files stay until M3), add PT_INTERP loading into the mmap region, file-backed MAP_PRIVATE mmap, full aux vector, arch_prctl TLS, then test a dynamic glibc hello and a dlopen test.
