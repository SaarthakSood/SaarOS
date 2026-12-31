# SaarOS v8.3 stability audit - changes (2026-11-11)
Verified with: make (0 warnings, -Wall -Wextra), make test (66/66 + persistence), QEMU boot matrix, GUI e2e (dock click -> Notepad -> typing).

## Bugs fixed (each with a regression check that failed before the fix)
1. heap.c   kmalloc((size_t)1<<32) / (size_t)-1 returned a tiny block (rounding mask ~15u truncated to 32 bits) -> heap overflow. Now NULL.
2. syscall.c  kernel wrote into user PROT_READ mmap pages for read()/readdir()/file_read/get_event/wallpaper-name (CR0.WP=0, only read permission was checked). user_range_ok now takes a `write` flag.
3. usermode.c only 256 KiB of the 4 MiB user window was zeroed per run -> heap/stack data leaked between programs. Whole window zeroed.
4. user/libc.h malloc(SIZE_MAX) and malloc(2^32) returned bogus blocks (int truncation in sbrk call). Now NULL.

## Bugs fixed by inspection (not runtime-testable without clock/IO fault injection)
5. timer.c  sleep_ms: ms*hz overflowed 32 bits for sleeps > ~12 h.
6. hw.c     HW_UPTIME_MS: ticks*1000 overflowed 32 bits after ~12 h uptime.
7. port.h   outsw lacked a "memory" clobber (compiler could reorder buffer stores past the disk write).
8. fs.c     fs_write modified the in-memory file table before the data was written; an I/O error left the table pointing at garbage.

## Cleanup
- Removed unreferenced code: gfx_blit, gfx_gradient, gfx_text_scaled, pmm_reserve, cpu_idle_hook (+ prototypes).
- About window said "32-bit operating system".
