# SaarOS Linux compatibility: implementation progress

Updated: 2026-11-19 (stage 2b added)
Base: SaarOS v8.13 (kernel stays native; Linux compatibility is an optional ABI/runtime subsystem)

## Completion rule
A stage is complete only when its gate tests ran on the real target (QEMU + GRUB ISO) and passed. Everything below is from runs in this pass; nothing is carried over from earlier claims.

## Toolchain used in this pass
qemu-system-x86_64 8.2.2 (TCG, `-cpu max`), grub-mkrescue, xorriso, musl-gcc 1.2.4 (Ubuntu 24.04). The Linux test ELFs were rebuilt from `lx/*.c` with musl (committed copies in `lx/prebuilt/` are the rebuilt ones).

## Stage 1: static ELF + Linux syscall baseline: VERIFIED
- RDRAND-only secure RNG (getrandom, /dev/urandom, AT_RANDOM), refuses to run instead of falling back to weak bytes.
- `lxhello` (rebuilt from the expanded source, includes getrandom flag + /dev/urandom assertions) exits 42 in the VM: PASS.
- `lxsegv` killed by page fault, `lxabort` ends with signal 6, unknown file reported, native app still runs afterwards: PASS.
- Scenario `linux`: 10/10.

## Stage 2: process management + isolated address spaces: VERIFIED (gate met, with limits below)
Implemented (new/changed files: `src/proc.c`, `include/proc.h`, `src/vmm.c`, `src/linux.c`, `src/isr.S`, `src/idt.c`):
- `vm_space_t`: per-process PML4/PDPT/PD, private demand-zero 4 KiB-page user window (same virtual layout 0x800000..0xC00000, different physical frames), per-process VMAs for the mmap region. Kernel mapping is shared and supervisor-only. Boot space and native (int 0x80) apps are unchanged.
- `proc_t`: PID/PPID, own address space, own 32 KiB kernel stack, saved kernel RSP, FXSAVE area, FS base, brk, per-process fd table.
- Scheduler: round-robin, timer-preemptive while the process is in ring 3, cooperative at blocking syscalls (wait4, pipe read/write, nanosleep). TSS.rsp0, CR3, FPU and FS base are switched per task. Deadlock (everything blocked, nobody sleeping) is detected and the processes are killed.
- Syscalls: fork, vfork (as fork), clone(SIGCHLD only), execve (ELF validated before the old image is destroyed; argv/envp/auxv rebuilt; O_CLOEXEC honoured), wait4 (pid / -1, WNOHANG, ECHILD), exit/exit_group, kill/tkill/tgkill (kill of other processes works), getpid/getppid/gettid, pipe/pipe2, dup/dup2/dup3, fcntl (DUPFD, GETFD/SETFD, GETFL/SETFL O_NONBLOCK), blocking nanosleep.
- Faults in a Linux process kill only that process with the matching signal (SIGSEGV/SIGILL/SIGFPE/SIGBUS); the parent sees it in wait4.
- After each run the kernel prints free physical frames before/after.

Gate tests (`python3 tests/vm_drive.py linux2`, 22 checks, run 5 times in a row: 22/22 each time):
| Program | What it proves |
|---|---|
| `lxfork` | fork returns 0/pid; distinct PIDs; getppid; memory (global, heap, mmap, stack) isolated in both directions; wait4 status; ECHILD; 5 children reaped with wait(-1); WNOHANG |
| `lxexec` | fork+execve of lxhello (exit 42), argv/envp delivery, ENOENT, exec'd lxsegv dies with SIGSEGV, exec'd lxabort with SIGABRT, dup2+pipe survive exec, O_CLOEXEC |
| `lxpipe` | 30000 bytes through a 4096-byte pipe between two live processes (checksummed), 200-step ping-pong over two pipes, EPIPE, EOF, O_NONBLOCK/EAGAIN, dup |
| `lxmulti` | two 300 ms CPU burners finish in 310-320 ms (serial would be >= 600 ms) so they truly run concurrently; a syscall-free user-mode spinner is preempted and killed with SIGKILL; NULL write kills only the child; sleepers wake in deadline order; orphan reparenting |
Every program exits 42 and the run ends with `free frames N -> N (no leak)`.

Full regression (`sh tools/run_all_tests.sh`): build warnings 0; host fs tests, host stress + compat, host VFS/ZIP under ASan/UBSan, QEMU selftest + reboot persistence, and ISO scenarios boot 14/14, gui 6/6, files 11/11, persist 7/7, damaged 6/6, compat 5/5, crash 12/12, linux 10/10, linux2 22/22, matrix 7/7. Totals: 336 PASS, 0 FAIL (`results/test_results.txt`).

## Stage 2b: copy-on-write fork + MAP_FIXED/hints: VERIFIED
- PMM frames are reference counted (`refs[]`); `fork` shares every populated page read-only with a COW bit in both address spaces; a write fault copies the page, or just re-enables write when the writer is the last owner. CR0.WP is set so kernel writes (e.g. `read()` into a shared buffer) also fault and copy. `mprotect` never makes a shared page writable.
- `mmap`: MAP_FIXED (replaces), MAP_FIXED_NOREPLACE (EEXIST), free address hints honoured, inside the 512 GiB region 0x8000000000..0xFFFFFFFFFF. MAX_VMA raised 64 -> 256.
- `lxcow` (part of `linux2`, now 27/27): 48 MiB process forks consuming 168 KiB of RAM (an eager copy would use 49152 KiB); child writing 100 pages copies exactly 400 KiB; grandchild (3 sharers) isolated; read() into a COW page copies first; last owner reclaims without copying; PROT_READ shared page + child mprotect isolated; MAP_FIXED/NOREPLACE/hint/EINVAL/window-refusal cases. fork call itself measured under one 10 ms tick.
- Mutation check: with CR0.WP disabled the test fails (`lxcow FAIL 13`); an earlier weak version of that check did not catch it and was fixed.
- Full regression after 2b: 341 PASS, 0 FAIL, 0 build warnings (boot 14, gui 6, files 11, persist 7, damaged 6, compat 5, crash 12, linux 10, linux2 27, matrix 7, selftest, host tests).

### Known limits of stage 2/2b (not hidden)
- The ELF image + stack still live in the fixed 4 MiB window at 0x800000 (static, linked there, or static-PIE). Everything else (mmap, MAP_FIXED, hints) uses the 512 GiB region. No full 47-bit layout, so a normal PIE/ld.so image at 0x400000/0x7f... addresses does not fit yet; this must change for dynamic loading (stage 4). MAP_FIXED inside the window is refused.
- mremap: shrink, grow in place, or MAYMOVE (moves page-table entries, no copy); verified in lxcow (data kept, zero tail, large realloc). MREMAP_FIXED/DONTUNMAP not supported. No file-backed shared mappings, no NX.
- Signals: only default actions (terminate) via kill/faults. No handlers, masks, sigreturn. SIGPIPE is not delivered; write returns EPIPE.
- Kernel stacks have no guard page. Kernel code is not preemptible (by design for now).
- Single CPU. Scheduling quantum is one 10 ms tick. No priorities, no process groups/sessions, no setuid.
- Open files use the existing global VFS (16 vfs descriptors total across all processes).
- Process table is 32 entries; argv/envp limited to 38 strings and 8 KiB.
- stdin is still always EOF.

## Remaining roadmap and hard gates
| Stage | Status | Gate |
|---|---|---|
| 1. Static ELF + syscalls | DONE (verified) | linux 10/10 |
| 2. Processes/address spaces | DONE (verified, limits above) | linux2 22/22 |
| 2b. COW fork + MAP_FIXED | DONE (verified); full 47-bit image layout still open | lxcow in linux2 |
| 2c. Arbitrary image addresses (ET_EXEC at 0x400000, PIE high bases), NX | Not started (mremap done) | ELF linked at default addresses runs |
| 3. Threads + signals | Not started | pthread create/join, mutex/condvar, futex block/wake, signal handler round trip |
| 4. Dynamic ELF loader | Not started | dynamically linked musl and glibc hello |
| 5. Linux filesystem surface | Not started | 10k-file rootfs, /proc, /sys, /dev/shm, memfd_create, statx |
| 6. IPC + events | Not started | epoll loop, unix sockets, cross-process IPC |
| 7. Network | Not started | TCP fetch + DNS + UDP |
| 8. Graphics | Not started | headless Chromium dump-dom, then visible window |
| 9. Brave | Not started | real Brave binary headless + desktop smoke test |

Brave is NOT running and nothing here claims it is. Stages 2c-9 are open.

## Stage 3 + native multitasking (this drop) — all scenarios pass (boot 14, gui 6, files 11, persist 7, damaged 6, compat 5, crash 12, linux 10, linux2 27, linux3 24, multitask 8, matrix 7)
- Threads: clone(CLONE_VM|SIGHAND|THREAD|FILES|FS...) incl. SETTLS, PARENT_SETTID, CHILD_CLEARTID; gettid/getpid/tgid; exit vs exit_group; fault or fatal signal kills the whole group; real futex (WAIT/WAKE/BITSET/REQUEUE, timeouts); sched_yield now yields. musl pthread mutex/condvar/join/detach/TLS verified (lx/lxthread.c).
- Signals: rt_sigaction/sigprocmask/sigpending/sigsuspend/sigaltstack/rt_sigreturn, x86-64 rt_sigframe (ucontext editable, FXSAVE saved), SA_SIGINFO/ONSTACK/NODEFER/RESETHAND, per-thread masks, kill/tkill/tgkill, handlers for SIGSEGV/SIGILL/SIGFPE, delivery from syscall return, timer IRQ and faults, nanosleep/futex EINTR (lx/lxsig.c).
- Known limits: pipe read/wait4 are not interrupted by signals (EINTR only for nanosleep, futex, sigsuspend); no SIGPIPE on write; no SA_RESTART; clone(CLONE_VFORK) (posix_spawn) not supported; leader calling exit(60) with live threads = exit_group; futexes are private (not shared across processes).
- v8.14 multitasking: native int-0x80 desktop apps are now scheduled processes (own address space, kernel stack, heap break, VFS fd ownership). Desktop loop runs in the boot task (proc_set_boot_driven + proc_run_slice); up to 4 apps at once (one instance per app, window slot each, per-slot event queues, hover coalescing, key focus = top window). Legacy single-app path (selftest, `run`) unchanged.
- Still open: stage 2c (ELF at natural 0x400000 needs kernel moved out of low memory), SA_RESTART/EINTR for pipes, shared-memory futex, per-window focus polish (Alt-Tab), resizable app windows.

## 2026-11-24 continuation: M1 audit + environment gate (not a milestone completion)

Starting source: uploaded `SaarOS_v8_14_threads_signals_multitask.zip` (directory `SaarOS_v8_13/`). The source tree identifies itself as the v8.13 base with v8.14 native multitasking changes; the bottom of this file is the authoritative prior state.

### Fresh checks in this session
- `make -j4`: PASS; full kernel + native user apps + embedded Linux test ELF build completed with **0 compiler warnings**.
- `make host-fs-test`: PASS, 22/22.
- `make host-stress`: PASS, 28/28 plus v8.11 image compatibility 6/6.
- `make host-vfs-zip`: PASS, 37/37 under ASan/UBSan.
- QEMU/GRUB/musl executables (`qemu-system-x86_64`, `grub-mkrescue`, `xorriso`, `musl-gcc`) are absent in this environment. `apt-get update && apt-get install ...` was attempted but timed out before packages became available. Therefore **no QEMU scenario was run in this session**; none of the existing VM scenario results are re-claimed here.

### M1 code audit findings
- Existing stage-3 signal machinery is present (`rt_sigaction`, masks, alt stack, sigreturn, signal delivery), but `SA_RESTART` is not defined/implemented.
- `pipe_read`/`pipe_write` and `proc_wait` sleep in scheduler queues without checking pending deliverable signals on wake; this matches the documented EINTR gap.
- `pipe_write` returns `-EPIPE` but does not queue/deliver SIGPIPE.
- `CLONE_VFORK` is not implemented; `clone` dispatch only supports the existing thread flags or `SIGCHLD` fork form.
- Futex keys are `(address-space pointer, virtual address)`, so shared mappings across fork cannot share wait queues yet.
- `do_mmap` and VMM mappings remain anonymous/private in the Linux ABI path; there is no shared-anonymous backing object.
- The ELF loader still assumes the fixed 0x800000 image window. The kernel linker script starts at 1 MiB and the boot stub identity-maps the first 4 GiB with 2 MiB pages. This confirms that loading an ET_EXEC at 0x400000 would collide with the currently identity-mapped kernel region / existing fixed-window assumptions.

### M1 stage 2c design note: free the natural ELF address range safely

Do not patch around this by clobbering the identity map. The current boot contract, kernel pointers, PMM frame access, page-table access, boot stack, framebuffer/VGA access, and Multiboot info all rely on low physical addresses being directly identity-addressable.

Recommended direction: introduce a higher-half kernel virtual base while retaining a temporary low identity map for boot transition and physical-memory access. The Multiboot entry remains 32-bit; the stub must construct both the temporary identity mapping and the higher-half mapping, jump to a higher-half entry, and switch to a higher-half stack before dropping any low mappings. Linker symbols and every absolute/relocation-sensitive boot reference must be reviewed. Keep a small low identity window for physical page-table/frame access initially, rather than removing it in the first pass. Then change PMM direct-map assumptions deliberately (prefer a defined phys-to-virt/virt-to-phys layer), and keep user mappings isolated from supervisor kernel mappings.

Alternatives considered:
1. **Only free 0x400000 by carving holes in the identity map:** not recommended. The current 2 MiB identity leaves are broad, and splitting them around kernel sections, boot data, stacks, modules, and future physical allocations is fragile; it also does not provide a robust general ELF layout.
2. **Relocate kernel to a higher-half virtual base with dual mapping during transition:** recommended. More work up front, but establishes a clean separation between kernel virtual addresses and user ELF addresses and is the foundation needed for ET_EXEC + PIE + dynamic loader layouts.
3. **Load ET_EXEC at a non-default compatibility base:** rejected for this milestone because it does not prove a normal non-PIE musl ELF linked at 0x400000, as required by the gate.

Implementation should be a separate, reviewable boot/MMU change with explicit linker, boot-stub, page-table, PMM, stack, and Multiboot audits. Add a minimal non-PIE musl test linked at its toolchain default address before changing the loader. The M1 gate must include that binary plus all requested `abi` tests and the complete old QEMU matrix.

### Stop point
No M1 implementation changes were made in this session because the VM toolchain could not be installed and the M1 changes alter blocking, signal delivery, shared-memory lifetime, and boot address-space invariants. Per project rules, tests must be authored first and every change must be proven in QEMU. M2 is blocked on M1 (especially 2c); M3 work is not started. Existing host filesystem checks are regression evidence only, not completion of the Linux filesystem milestone.

## M1 part 1 - EINTR / SA_RESTART / SIGPIPE (QEMU-verified)
- Blocking pipe read/write and wait4 now return an internal LX_ERESTART when a deliverable signal arrives. linux_syscall turns that into -EINTR, or, if the handler has SA_RESTART (or nothing is deliverable), rewinds RIP by 2 and re-executes the syscall after the handler returns.
- pipe write with no reader posts SIGPIPE (default = kill, handler = runs, SIG_IGN = EPIPE only).
- New test lx/lxabi.c + scenario `abi` (18/18). lxpipe now sets SIGPIPE to SIG_IGN before its EPIPE check (real Linux behaviour; the check itself is unchanged).
- All old scenarios re-run in QEMU and pass: boot 14, gui 6, files 11, persist 7, damaged 6, compat 5, crash 12, linux 10, linux2 27, linux3 24, multitask 8, matrix 7. Build: 0 warnings.
- Still open in M1: CLONE_VFORK, MAP_SHARED anonymous across fork, shared futex, higher-half kernel / natural ELF addresses, sleep/poll restart semantics.
- third_party/ubuntu_debs/: libc6 (glibc), busybox-static, fonts-dejavu-core downloaded for M2/M3/M7 (not yet used by the kernel).

## M1 part 2 - MAP_SHARED anon, shared futex, CLONE_VFORK (QEMU-verified)
- MAP_SHARED|MAP_ANONYMOUS: pages are populated at mmap time (max 128 MiB) and tagged PTE_SHR (bit 11). vmm_space_clone keeps one writable frame in parent and child (no COW). mprotect preserves the tag. Frames are freed by the existing refcount.
- Futex: key is now (address space, virtual address) for private memory and the PHYSICAL address (as == NULL) for PTE_SHR pages, so FUTEX_WAIT/WAKE/REQUEUE work between processes through shared memory.
- vfork (syscall 58) and clone(CLONE_VM|CLONE_VFORK|SIGCHLD) (musl posix_spawn): parent sleeps until the child execs or exits; the new stack pointer is honoured. LIMIT: the child gets a COW COPY of the parent's memory, not the real shared address space, so writes the child makes are NOT visible to the parent (musl posix_spawn cannot report an exec error through its args block; it still runs and reaps correctly).
- lxabi extended (items 8-11); scenario `abi` 18/18; all 12 older scenarios pass again; build 0 warnings.
- Git tag kernel-stable-m1p1 = last snapshot before this part.
- Still open in M1: higher-half kernel / ELFs at natural addresses (0x400000), sleep/poll restart semantics.

## M2 part 1 - dynamic linking (QEMU-verified)
- PT_INTERP supported: elf_prepare records the interpreter path, load_interp() maps ld.so (ET_DYN) into the mmap region and elf_build sets AT_BASE / AT_ENTRY / AT_PHDR / AT_HWCAP2 and starts at the interpreter entry. Main program must be PIE (ET_DYN) for now.
- New fd type FT_MEM: read-only files embedded in the kernel image (open/read/pread/lseek/fstat/stat/access/mmap). Names: lib64/ld-linux-x86-64.so.2, lib/x86_64-linux-gnu/libc.so.6, lib/libplug.so. Paths longer than 31 bytes now return ENOENT on open() without O_CREAT (ld.so probes long glibc-hwcaps paths). Unique st_ino per embedded file (ld.so identifies loaded objects by dev+ino; same inode made dlopen return libc).
- LAYOUT FIX: embedded programs/libs now live in a separate .initrd segment at 16 MiB (linker.ld, reserved in pmm). Before, a >8 MiB kernel image overlapped the 8-12 MiB user window and was shadowed (kernel stack page faults forever). Keep kernel_end < 0x800000 (now 0x63f010).
- lx/lxdyn.c (glibc 2.39, PIE, prebuilt via tools/build_dyn.sh): printf, malloc, qsort, snprintf, clock_gettime, getpid, pthread_create (clone3 -> ENOSYS fallback works), thread-local isolation, dlopen/dlsym/dlclose of lib/libplug.so, failing dlopen. Scenario `dyn` 7/7.
- All 13 older scenarios pass again; build 0 warnings.
- Open in M2: musl dynamic (ld-musl), page cache for file mmap (still copies), vDSO (glibc falls back to the syscall), non-PIE dynamic executables (need 0x400000, see DESIGN_HIGHER_HALF.md), libm/other libs in the initrd.

## Dock artwork + open flake
- Dock icons for Files, Notepad, Calculator, Settings, Trash, Power, System, About are now bitmaps (assets/icons/*.png -> tools/mkicons.py -> src/icons.c, drawn with gfx_blit_argb). Trash keeps its "has items" dot. gui 6/6.
- OPEN: `linux3` failed ONCE (lxthread: exit code / OK line / FAIL checks, 21/24) in one regression sweep, then passed 12 times in a row (24/24) on the same build. Cause not found. Suspects: a rare thread/futex race (shared-futex key change in M1 part 2) or a test timeout on a loaded host. Re-run linux3 several times after any change to futex/thread code and keep build/vmtest/linux3.serial.log on failure.
