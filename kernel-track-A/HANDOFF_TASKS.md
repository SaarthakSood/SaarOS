# HANDOFF: six SaarOS workstreams

Read `TASK_EXECUTION_REPORT.md`, `AGENTS.md`, `HANDOFF.md`, `LINUX_COMPAT_PROGRESS.md`, and `SAAROS_HARDWARE_STATUS_v8_12.md` before editing.

## Delegation order

### Agent A: compositor / dirty rectangles
- Own: `src/gui.c`, `src/gfx.c`, `src/dirty_rect.c`, `include/dirty_rect.h`, tests.
- Preserve the shadow-buffer delta flip as a fallback.
- First design a complete invalidation map. Every pixel-changing action must invalidate the affected region; full invalidation is mandatory on wallpaper/display-mode/resize changes.
- Add a hosted compositor/damage test proving no changed pixel is omitted. Add QEMU `gbench` before/after results. Do not claim near-zero idle CPU based on a host unit test.

### Agent B: scheduler / process isolation
- Audit existing `src/proc.c`, `src/vmm.c`, `src/isr.S`, `src/idt.c` before changing anything; this work is already substantially present.
- Focus on race review, interrupt-state invariants, stack lifetime, address-space teardown, and repeated `linux3`/`multitask` regressions.
- Avoid rewriting the scheduler without a demonstrated failing test.

### Agent C: Intel e1000
- Add a separately reviewed PCI/e1000 driver with DMA-safe descriptor rings, bounded polling/interrupt handling, RX buffer ownership, reset/timeouts, and safe shutdown.
- Add QEMU `-device e1000` tests. Driver detection alone is not completion.
- Only then add Ethernet and a minimal network stack; keep NIC settings honest until link and packet tests pass.

### Agent D: USB mass storage
- Extend xHCI without regressing existing HID keyboard/mouse support.
- Implement bulk endpoints and USB Mass Storage Bulk-Only Transport with SCSI inquiry/capacity/read commands. No write command is needed for the requested read-only mount.
- Reuse `fat_ro.c` and the `ro/` VFS hooks only after block reads pass. Verify every write path under `ro/` fails closed.

### Agent E: ACPI / battery / audio
- Split ACPI table discovery/validation, AML evaluation (or a clearly bounded supported subset), EC battery methods, and audio bus/device drivers into independent milestones.
- Start with QEMU ACPI tables and a documented virtual audio device. Never show a percentage or volume state unless read from hardware.

### Agent F: Linux ABI / browser
- Start from actual `lxsys` traces and browser syscall traces, not a guessed syscall list.
- Keep dynamic ELF loading, network sockets/TLS, graphics, and browser packaging as separate gates.
- Brave/Opera are not complete until the actual browser binary starts and passes both headless and desktop smoke tests. Do not label an Ubuntu live ISO as a SaarOS-native browser port.

## Required handoff from every agent

Each agent returns a patch plus a short `HANDOFF.md` containing: exact changed files, architecture decisions, commands run, full test output, untested paths, known limitations, and the next single gate. Keep all changes in the same dual-project tree and return the updated ZIP. No placeholder implementation may be marked DONE.
