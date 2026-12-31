# SaarOS security status (v20)

Written after an audit against the bug classes that keep showing up in Windows / macOS / Linux advisories (memory safety,
unchecked input in privileged code, filesystem metadata parsing, flooding / denial of service, missing hardware protections,
update supply chain). The CVE list in the ChatGPT research note was NOT verified (several entries look unreliable); only its
general lessons are used here.

## Checked and clean (tools run in the sandbox, hosted build)
- ASan + UBSan over the whole desktop: all 5 apps, all 14 Settings pages, crash selftest -> nothing.
- gcc -fanalyzer over every kernel source file -> nothing (only harmless variable-shadowing warnings).
- Format strings: kprintf only ever gets literal formats. Unsafe libc (strcpy/sprintf/gets): none on user-controlled data.
- User pointers: every syscall that takes one goes through user_range_ok / user_str_len (overflow-safe).
- Heap: double free and size wrap are caught.

## Fuzzed (tests run by `make test-host`, ASan/UBSan, runaway-read guard)
- SaarFS: 20000 corrupted disks; a volume that mounts read-only never changes a byte.
- FAT16/FAT32 read-only driver: 30000 corrupted volumes each.
- ELF64 parser: 200000 mutated images.
- Dirty-rect set, keyboard layouts, notification limiter: unit tests.

## Fixed in this round
- Notification flooding: an app is limited to 3 per 10 s, identical repeats within 30 s are dropped, one app can hold at most 5
  history entries (it can no longer push other apps' notifications out). Kernel "System" messages are exempt from the rate limit.
- Hosted build now compiled with -fstack-protector-strong and _FORTIFY_SOURCE=2.

## NOT done (needs QEMU or real hardware to develop and test; I could not boot the kernel in the sandbox)
1. **No NX / W^X.** Every page is executable (see the comment in linux.c, "no NX yet"). Needs EFER.NXE, 4 KiB user mappings and
   per-segment permissions. Biggest gap.
2. No SMEP / SMAP (SMAP also needs stac/clac around every direct user-memory access in syscall.c). No KASLR. No stack canaries
   in the kernel (it is built with -fno-stack-protector; needs a __stack_chk_guard and __stack_chk_fail).
3. Syscall fuzzing from real ring 3 (hosted build has the pointer checks switched off). Planned as a user program for QEMU.
4. Per-app syscall allow-list (pledge-style: Calc does not need files or notifications). Needs a run on the real kernel to be
   sure no legitimate call is blocked.
5. ELF validator (Rust crate saar_elf, called by linux.c before anything is mapped) is wired in; the FAT driver (fat_ro.c) is covered by its own tests.

## Design rules (user-facing "bugs" of other systems that SaarOS must not have)
- No forced updates, no automatic reboot, no telemetry, no ads, no account needed. If an updater is ever added: signed packages
  only, user decides when, rollback possible.
- A buggy or hostile app can crash only itself (ring 3, watchdog in the hosted build), cannot flood the screen (notification
  limits above), cannot fill the history with its own entries.
- Corrupt disks degrade to read-only instead of crashing or writing.
