# SaarOS Unified Feature Alignment (2026-11-11)

This document is the shared contract for the next engineering pass. It is deliberately explicit about implemented code, foundations, and unavailable runtimes. Do not mark a feature complete merely because an interface or metadata record exists.

## Product direction

SaarOS is an independent x86_64 desktop OS, not a Windows reskin. Preserve the existing kernel and evolve it through testable subsystems. Keep the desktop responsive, local-first, keyboard-accessible, and visually consistent. Prefer small, auditable modules over one large rewrite.

## Current source facts

- x86_64 long-mode kernel; ring-3 user programs enter through `int 0x80`.
- One user program is active at a time in a shared 4 MiB user window. There is no general scheduler or per-process address-space model yet.
- GUI has a compositor, windows, dock, launcher, snapping, and four virtual desktops.
- Current applications are linked into the kernel image as flat binaries.
- SaarFS is a flat fixed-table filesystem. VFS supports RAM and disk files, but names are limited to 31 characters and VFS file buffers are limited to 64 KiB.
- No production TCP/IP, DNS, TLS, Linux syscall ABI, Win32/PE runtime, or Android runtime is present in this source tree.

## Workstream A: Desktop and adaptive context menu

### Implemented in this pass
- Desktop right-click menu remains limited to empty desktop space.
- Menu is clamped to the work area.
- Mouse hover highlights an item.
- Keyboard Up/Down moves selection, Enter activates, Escape closes. Other keys are consumed while the menu has focus.
- Actions remain backed by existing functionality: Launcher, Settings, System Information, About SaarOS.

### Required next integration
- Define a context target model: desktop, file, folder, app shortcut, window, selection, dock item.
- Add a central action registry with stable IDs, labels, enabled predicates, target predicates, and callbacks.
- Ranking should combine target relevance, explicit pinning, recent use, and frequency. Never hide essential actions solely due to ranking.
- Add user-pinned actions, search/filter, separators, keyboard focus, accessibility names, and deterministic fallback ordering.
- Do not expose file/folder actions until a real file manager and object model exist.
- Keep actions declarative; do not duplicate business logic inside menu rendering/input handlers.

## Workstream B: Application and package system

### Implemented in this pass
- Added `include/appmgr.h` and `src/appmgr.c`.
- Added a versioned `.sapp` metadata header: magic, header size, package version, architecture, ABI, payload length, FNV-1a payload checksum (corruption detection only, not a security signature), and package name.
- Package validation rejects malformed headers, wrong architecture/ABI, invalid names, length mismatch, and checksum mismatch.
- Added compatibility classification for `.sapp`, `.elf`, Linux package formats, `.exe`/`.msi`, `.apk`, and web app file types.
- Added shell commands `appcheck <filename>` and `pkgcheck <stored-file>`.
- Package storage/removal API is present but requires a mounted SaarFS volume. Stored packages are not executable yet.

### Hard limitation
`.sapp` validation is not a working installer/runtime. No general ELF64 loader, dynamic linker, relocations, per-process address spaces, process lifecycle, or package dependency manager exists. `appmgr_classify_filename` deliberately reports those gaps instead of claiming compatibility.

### Required next integration
1. Process abstraction: PID, state, saved CPU context, kernel stack, exit status, parent/child relationship.
2. Per-process page tables and safe map/unmap ownership.
3. Scheduler/context switch and timer-driven preemption, initially single-core.
4. Process cleanup and descriptor ownership.
5. Validated ELF64 loader with segment permissions, bounds checks, entry validation, and relocation policy.
6. Package install database, dependency metadata, permissions, upgrade/rollback, uninstall cleanup.
7. Native system API and IPC contract.

Do not implement concurrent user apps before steps 1-4 are correct and tested.

## Workstream C: Brave browser

Goal: integrate the official Brave Browser as a first-class SaarOS application while retaining Brave's own browser features and security model.

### Required integration surfaces
- Browser process/window lifecycle and taskbar identity.
- URL/default-handler registration.
- File picker, downloads directory, file associations.
- Clipboard, notifications, drag/drop, external links.
- Display scaling, keyboard shortcuts, accessibility, multi-window/profile support.
- Browser updates and profile/data storage permissions.

### Reality check
Brave is Chromium-based and depends on a substantial userspace, graphics, storage, and networking environment. SaarOS currently lacks the Linux ABI/runtime and production network/TLS stack needed to run the normal Brave Linux build. The practical first proof is to run Brave in a Linux VM or compatibility environment while designing SaarOS integration APIs. Do not attempt to load Brave's Linux binary directly as a native SaarOS program.

## Workstream D: Broad app compatibility

Compatibility is a stack of runtimes, not a CPU bitness checkbox.

| Target | Required subsystem | Current state |
|---|---|---|
| Native `.sapp` | SaarOS package format + ELF loader + process model | Metadata validation only |
| Native ELF64 | ELF loader, memory mapping, ABI | Not implemented |
| Linux apps | Linux syscall ABI, ELF interpreter, shared libraries, filesystem, devices | Not implemented |
| Windows apps | PE loader + Win32 APIs + Wine/Proton-grade services | Not implemented |
| Android APK | APK package manager + ART + Android framework/services | Not implemented |
| PWA/web apps | Browser engine + network/TLS + storage integration | Not implemented |

The unified Application Manager should detect the package format, show the exact runtime requirement, explain missing dependencies, request permissions, install/uninstall cleanly, and never claim an unsupported package is runnable.

## Workstream E: Performance and code health

- Preserve the existing boot path and validate each change with a clean build and QEMU.
- Profile before optimizing. Do not remove code solely to reduce line count.
- Track kernel heap, physical frames, page faults, compositor frame time, and application startup time.
- Audit integer overflow, pointer validation, ownership, cleanup paths, interrupt-state transitions, and buffer limits.
- Avoid heap allocation in hot rendering paths where fixed buffers are practical.
- Add regression tests for each repaired bug. Keep warnings at zero.

## Verification contract

For every PR/change set, report:
- Exact files changed and why.
- `make clean && make -j2` result.
- `make test` result, with full serial output when possible.
- QEMU GUI checks for mouse, keyboard, launcher, windows, dock, snapping, virtual desktops, and app input.
- Any test not run and the environment reason.
- Known incomplete features. Never turn “builds” into “works at runtime.”

## Claude integration instructions

1. Read `SAAROS_MASTER_AUDIT_2026-11-11.md`, this file, and `HANDOFF.md` before editing.
2. Treat the current source as the baseline. Do not replace the kernel or discard the package-validation work.
3. First verify the context-menu keyboard changes and the new `appcheck`/`pkgcheck` shell commands in QEMU.
4. Review `appmgr.c` for edge cases and add tests before expanding its API.
5. Make the next changes in dependency order: process model -> per-process memory -> scheduler -> ELF loader -> package install lifecycle -> native API/IPC -> networking -> Brave integration -> Linux/Windows/Android compatibility.
6. Keep desktop UX, package metadata, runtime APIs, and compatibility reporting aligned through shared headers/contracts.
7. Do not build placeholder buttons that imply an unavailable runtime works. Surface clear “not available yet” status instead.
8. Run a full source audit for stale declarations, dead code, duplicate logic, ownership bugs, and documentation drift after integration.

## This pass: exact status

- Implemented: context-menu keyboard navigation and escape/enter handling.
- Implemented: `.sapp` header validation and checksum test cases in the kernel self-test.
- Implemented: filename-based compatibility report and shell inspection commands.
- Built: clean host build succeeded with zero compiler warnings.
- Not verified: QEMU runtime/self-tests and GUI interaction, because this environment does not have `qemu-system-x86_64` installed.
- Not implemented: general app execution, Linux/Windows/Android runtimes, Brave execution, TCP/IP/DNS/TLS, multiprocess scheduler.

## Alignment pass 2 (v0.8.5) - what was finished / fixed

QEMU 8.2 was available this time. `make clean && make -j2`: 0 warnings. `make test`: SELFTEST PASS (0 failed), PERSIST PASS.

Finished the half-done parts of the previous pass:
- **appmgr bug:** a 23-char package name validated but could never be stored (`app-` + name + `.sapp` > 31 chars). Limit is now `SAAR_PACKAGE_NAME_MAX` = 22, enforced in validation.
- **appmgr:** `appmgr_remove_package` took a parameter named `filename` but needs a package *name*; renamed. Format detection is now case-insensitive (`SETUP.EXE`).
- **appmgr lifecycle was API-only.** Added `appmgr_install_file`, `appmgr_list` and shell `pkginstall` / `pkglist` / `pkgrm`, with selftests for install -> list -> reject corrupt -> remove.
- **Context menu:** hard-coded 4 items replaced by a declarative action registry (`ctxmenu.c`): stable IDs, target mask (desktop/file/folder/app/window/selection/dock - only desktop is offered), enabled predicates, pinned/most-used/most-recent/registry-order ranking, cap of 12. 5 selftests.
- **Context-menu bug:** hover re-selected the item under the pointer every frame, so Up/Down did nothing whenever the pointer sat on the menu (clamped menus near screen edges). Hover now only applies when the mouse moves. Verified in QEMU screenshots.

Still NOT done (unchanged, in dependency order): process model -> per-process page tables -> scheduler -> ELF64 loader -> package install lifecycle that can EXECUTE -> native API/IPC -> network/TLS -> Brave -> Linux/Windows/Android. No UI yet for pins or for an Apps page; `appmgr` is shell-only.
