# SaarOS Master Audit and First Implementation (2026-11-11)

## Scope
Inspected the uploaded `saaros_v8_x64_audited.zip` source tree and performed a clean host build. This report separates source-backed facts from unverified runtime behaviour.

## Baseline verified from source
- x86_64 long-mode boot path and 64-bit kernel build.
- Ring-3 user-mode execution through `int 0x80`.
- A single shared 4 MiB user window and one program active at a time.
- 4-level page-table walk for VMM mappings and lazy page allocation.
- Basic GUI compositor, mouse input, window dragging/focus, snapping and four virtual desktops.
- ATA PIO storage, flat SaarFS, VFS and basic file syscalls.
- User applications are compiled to flat binaries and embedded into the kernel image via `src/userbins.S`.
- No network stack, Linux ABI, Windows API compatibility, Android runtime, general ELF process loader or multi-process scheduler was found in the inspected source.

## Build verification
Command: `make clean && make -j2`
Result: PASS. Kernel and user programs compiled and linked; no compiler warnings were emitted.

Runtime verification:
Command: `make test`
Result: NOT RUN. The environment does not contain `qemu-system-x86_64`; the test target exits with command-not-found (rc 127). This is an environment limitation, not a test pass or a SaarOS runtime failure. Claude/user can run the QEMU suite in an environment where QEMU is installed.

## First implementation started: desktop context-menu MVP
Changed `src/gui.c`:
- Detects the PS/2 right mouse button edge (button bit 1).
- Opens a bounded desktop context menu on empty desktop space.
- Menu placement is clamped to the desktop work area.
- Includes only actions that already have real implementations:
  - Open Launcher
  - Personalize (launches Settings)
  - System Information (opens existing System window)
  - About SaarOS (opens existing About window)
- Clicking outside dismisses the menu.
- Menu is drawn above the desktop and dock, below the pointer.
- File/folder/application-specific menus are deliberately not shown because a full File Manager and file-object context model do not yet exist.

This is a first functional slice, not the completed adaptive context-menu engine. Ranking, pinned actions, search, keyboard navigation, action registry and per-object menus remain future work.

## Critical architecture blockers for the larger vision
1. **Process model:** one user program at a time; no scheduler or per-process address spaces.
2. **Application loading:** applications are embedded into the kernel image; no disk-installed executable package/loader.
3. **Memory isolation:** VMM currently manages one user address space; process isolation must precede concurrent applications.
4. **Networking:** no TCP/IP, sockets, DNS or TLS stack found.
5. **Linux compatibility:** no Linux syscall/ABI layer, dynamic linker or general ELF loader.
6. **Windows compatibility:** no PE loader or Win32 API layer.
7. **Android compatibility:** no ART or Android framework services.
8. **Hardware/graphics:** current display path is limited; broad GPU/audio/device support is absent.

## Recommended engineering order
1. Verify current kernel/runtime behaviour under QEMU.
2. Build process abstraction, per-process page tables, scheduler/context switching and process cleanup.
3. Add a validated ELF64 loader and disk-backed native application packages (`.sapp`).
4. Build stable native system APIs and IPC.
5. Add networking (device driver + TCP/IP + DNS + TLS) and storage improvements.
6. Establish Linux compatibility as a separate major subsystem; use a Linux VM/environment for the earliest Brave proof-of-concept.
7. Integrate Brave with SaarOS windowing, files, notifications, clipboard and URL handling.
8. Evaluate Wine/Proton and Android runtime only after the core platform has the required process, memory, graphics and security foundations.
9. Build the unified Application Manager around explicit runtime/package metadata.

## Next verification requested
Run `make test` and GUI mouse interaction tests in QEMU. Specifically verify:
- Right-click on empty desktop opens the menu.
- Menu stays inside the display at all four corners.
- Each menu action performs the expected operation.
- Left-click outside dismisses it.
- Right-click over an existing window does not open the desktop menu.
- Existing dock, launcher, dragging, snapping and app input remain functional.


## Unified feature pass update (2026-11-11)

Additional files and changes after the initial audit:
- `src/gui.c`: keyboard navigation for the desktop context menu (Up/Down, Enter, Escape), selected-row rendering, and safer Settings action handling when another app is already running.
- `include/appmgr.h`, `src/appmgr.c`: versioned `.sapp` header validation, payload length/checksum validation, package storage/removal API, and honest extension-based compatibility classification. FNV-1a is only corruption detection, not a signature.
- `src/shell.c`: `appcheck` and `pkgcheck` commands for compatibility inspection and package validation.
- `src/selftest.c`: valid package, checksum rejection, and compatibility classification tests.
- `SAAROS_FEATURE_ALIGNMENT_2026-11-11.md`: unified feature contract and Claude handoff/dependency order.

Latest build: `make -j2` PASS after the clean build, no warnings. QEMU remains unavailable in this environment, so neither `make test` nor GUI runtime checks are verified.
