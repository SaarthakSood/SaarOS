# SaarOS Linux compatibility (v8.13, stage 1)

Goal: run unmodified Linux x86-64 programs, in the end Chromium-based browsers (Brave, Opera, Chrome, Edge) and Firefox.
A browser is a Linux program: it can only run on SaarOS once SaarOS speaks the Linux kernel ABI well enough. This file says exactly
what works, what was measured, and what stands between today and a browser. Nothing here is a promise; every "works" line has a test.

## What works today (tested: `make test`, 14 `linux:` checks, plus the full `tools/run_all_tests.sh`)
* **ELF64 loader** (`src/linux.c`): static `ET_EXEC` linked inside the 4 MiB user window (`-Wl,-Ttext-segment=0x800000`) and static-PIE (`ET_DYN`, loaded at the window base).
  Loads from the kernel image or straight from a VFS file (segments are read into place, no whole-file buffer). Refuses, with its own error code:
  PT_INTERP (dynamic) = -3, outside window = -4, wrong machine/class = -2, unreadable = -1.
* **Linux process start-up**: argc/argv/envp + auxv (AT_PHDR/PHENT/PHNUM/PAGESZ/ENTRY/RANDOM/PLATFORM/CLKTCK/EXECFN...), 16-byte aligned stack, `brk` heap, TLS via `arch_prctl(ARCH_SET_FS)`.
* **SYSCALL instruction**: `LSTAR` -> `syscall_entry` (isr.S) -> same trap frame as `int 0x80` (int_no 129) -> `linux_syscall`. Native apps keep `int 0x80`.
* **SSE/x87 enabled for user code** (CR0.EM=0, MP=1, CR4.OSFXSR/OSXMMEXCPT). musl `printf("%f")`, memcpy etc. run.
* **Secure random source gate**: CPUID-detected RDRAND backs `getrandom`, `/dev/urandom`, `/dev/random` and `AT_RANDOM`. If unavailable or hardware retries fail, calls return `-EIO` and Linux ELF launch is refused with error -6. There is deliberately no TSC/PRNG downgrade.
* **Syscalls implemented** (x86-64 numbers): read write open close stat fstat lstat lseek mmap(anon + private file copy) mprotect munmap brk rt_sigaction/rt_sigprocmask/sigaltstack (accepted, nothing delivered)
  ioctl(TIOCGWINSZ) pread64 readv writev access sched_yield mremap(ENOMEM) madvise nanosleep getpid gettid getppid exit exit_group kill/tkill/tgkill (terminates self) uname fcntl(F_GETFD/SETFD/GETFL/SETFL)
  getcwd getdents64 rename mkdir rmdir unlink umask gettimeofday getrlimit prlimit64 sysinfo getuid/gid/euid/egid prctl(PR_SET_NAME) arch_prctl time futex(WAKE=0, WAIT = EAGAIN/EDEADLK)
  sched_getaffinity set_tid_address clock_gettime clock_getres clock_nanosleep openat newfstatat set_robust_list getrandom rseq(ENOSYS) socket(EAFNOSUPPORT) readlink(EINVAL) fsync.
* **Paths**: `/tmp/x` -> RAM disk `ram/x`; `/x` -> SaarFS `x`; `/dev/null`, `/dev/zero`, `/dev/urandom`, `/dev/random` are real pseudo-devices; `/proc`, `/sys`, `/etc`, other `/dev` -> ENOENT.
* **Everything else returns -ENOSYS and is logged once** (`[linux] unimplemented syscall N (name)`); shell `lxsys` prints the counts of the last run. **This is the work-list generator**: run the next target, read the list, implement in that order.
* Test programs (`lx/*.c`, plain musl, static): `lxhello` (conformance: malloc, 3 MiB mmap path, mprotect, file I/O, stdio, uname, clock+sleep, getrandom, float, qsort, ENOSYS, isatty), `lxsegv`, `lxabort`.
  Shell: `linux lxhello`, `linux <vfs-file>`. Build needs `musl-gcc` (apt `musl-tools`); without it `lx/prebuilt/*.elf` (committed) are embedded.

## Known limits of stage 1 (measured or by design, not hidden)
* One process, one thread. No fork/clone/execve/wait, no signal delivery (a signal handler is accepted and never called), futex cannot block.
* ELF must be **static** and linked at 0x800000 (or static-PIE). A normal Linux binary links at 0x400000, which overlaps the kernel's identity map until per-process page tables exist.
* User window is 4 MiB total (code + data + brk heap + 256 KiB stack); `mmap` gets demand-paged memory from the VMM region (max 64 VMAs, no MAP_FIXED, no shared mappings, file mmap = private copy, read once).
* RDRAND is currently the only secure entropy source. Systems without RDRAND cannot launch Linux binaries yet; virtio-rng/other entropy sources still need implementation.
* Wall clock is the RTC value as shown in Settings (local time, not UTC); monotonic clock has 10 ms resolution (100 Hz PIT).
* Files: SaarFS 64 entries, 31-char paths, RAM-disk and fd-opened files capped at 64 KiB. stdin is always EOF. stdout/stderr go to the console/serial.
* Only tested on QEMU (`-M pc`, std-vga). VirtualBox/real hardware are still unverified.

## Road to a browser (ordered; each stage ends with a test that must pass before the next starts)
| # | Stage | Why a browser needs it | Gate test |
|---|-------|------------------------|-----------|
| 2 | **Process model**: PID, per-process PML4 (CR3 switch), kernel stacks, round-robin scheduler, `fork`/`execve`/`wait4`/`pipe2`/`dup*`; ELF at its natural 0x400000 address | multi-process (browser, GPU, renderer, network service) | two Linux processes run concurrently, pipe between them, exit codes via wait4 |
| 3 | **Threads + signals**: `clone(CLONE_THREAD...)`, per-thread TLS/FS, real futex, `rt_sigaction` delivery + `rt_sigreturn`, SIGSEGV handlers, `tgkill` | Chromium/V8 are heavily multi-threaded and use signal handlers | pthread + mutex + condvar test, signal round-trip test |
| 4 | **Dynamic loading**: `PT_INTERP`, `MAP_FIXED`, file-backed shared/private mmap with page cache, bigger VMA table, memory above 4 GiB in the PMM (`MAP_NORESERVE`/`PROT_NONE` reservations of many GiB) | Brave/Opera are glibc programs with dozens of `.so` files; V8 reserves a multi-GiB cage | run a dynamically linked musl/glibc `hello` with ld.so |
| 5 | **Real storage**: SaarFS v2 or an ext4/initramfs reader, virtio-blk/AHCI, `/proc/self/*`, `/proc/meminfo`, `/sys/devices/system/cpu`, `/dev/shm`, tmpfs, `memfd_create`, `statx`, `ftruncate`, `flock`, `fallocate` | a browser is 300+ MB in thousands of files and reads /proc and /sys at startup | boot a rootfs with 10k files, `find / | wc -l` equivalent |
| 6 | **Event + IPC syscalls**: `epoll*`, `eventfd2`, `poll/ppoll/pselect6`, `socketpair`, AF_UNIX (SCM_RIGHTS), `timerfd`, `signalfd`, `inotify`, `sendmsg/recvmsg` | Chromium's message loop and mojo IPC | epoll echo test across two processes |
| 7 | **Network**: virtio-net/e1000 driver, TCP/UDP/IP + DHCP + DNS (lwIP or own), AF_INET sockets, real entropy source | pages must load; TLS needs good randomness | `wget`-style static program fetches a page over TCP |
| 8 | **Graphics path**: first headless (no display): `chromium --headless --no-sandbox --disable-gpu --dump-dom about:blank`; then a windowed path (Wayland or X11 server/compat in SaarOS, or Ozone/DRM-like fb + input events) | windows, input, rendering | headless dump-dom works; then a window opens in the SaarOS desktop |
| 9 | **Brave / Opera**: same engine as Chromium; need `--no-sandbox` first (their sandbox uses namespaces/seccomp = later), fonts (fontconfig data), CPU feature flags via CPUID, `XSAVE`-aware context switch (AVX) | the actual apps | `brave --headless ...` then windowed |
Rough size: stages 2-4 are the core kernel work (weeks, not hours); 5-7 are large subsystems; 8-9 are integration. Brave and Opera are the same job as Chromium: there is no per-browser work until Chromium itself runs.
Cheaper first browser: NetSurf (small, framebuffer, few syscalls) can run after stages 2-5 (musl, static or dynamic) and proves the stack long before Chromium does.

## How to continue (any AI/human)
1. `make test` (needs qemu-system-x86, musl-tools optional, and a QEMU CPU model exposing RDRAND). 2. `linux <your static elf>` in the shell. 3. `lxsys` -> implement the top missing syscalls in `src/linux.c` `dispatch()`; add a CHECK in `src/selftest.c` and a program in `lx/` for each.
4. Never claim a browser (or any program) runs unless its run is in `results/test_results.txt`.
