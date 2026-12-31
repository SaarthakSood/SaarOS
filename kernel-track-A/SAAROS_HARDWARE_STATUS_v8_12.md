# SaarOS v8.12 hardware / VM status (measured, not assumed)

Every row below comes from a run recorded in `results/test_results.txt` (logs and screenshots in `evidence/`). Host used: Linux container,
QEMU 8.2.2 in TCG (software emulation, no KVM), GRUB 2.12 `grub-mkrescue`, xorriso. Reproduce everything with `./tools/run_all_tests.sh`.

| Target | Result | How it was tested |
|---|---|---|
| QEMU `-kernel` (Multiboot 1) | PASS | `make test` selftest 137 checks + reboot persistence |
| QEMU + **GRUB ISO**, BIOS, `-M pc`, std-vga, 256 MB | PASS | `vm_drive.py boot/gui/files/persist/damaged/compat` |
| same, 128 MB / 1 GB + 2 CPUs | PASS | `vm_drive.py matrix` (shell, disk detected, 1280x720 desktop drawn) |
| QEMU `-vga cirrus`, `vmware`, `virtio` | **Boots to the shell, NO desktop** (stays 720x400 text mode) | matrix. The gfx driver only drives Bochs/std-vga (BGA). Not a bug in this milestone, a known limit |
| QEMU `-M q35` | Boots, desktop draws, **no persistent disk** | q35 has no legacy IDE controller; the ATA driver probes primary-master IDE only |
| **VirtualBox (BIOS/Legacy)** | **NOT TESTED** | VirtualBox is not installable in the build container. The ISO is BIOS-bootable and the VBoxVGA path uses the same BGA registers as std-vga, but **no claim of VirtualBox compatibility is made** until someone runs it. Procedure: README_VM.md; VM settings: Type Other/Unknown 64-bit, EFI **off**, IDE controller with a blank VDI as Primary Master, ISO on Secondary Master, Graphics Controller **VBoxVGA** |
| Real PC | NOT TESTED | |

Input: keyboard tested with QMP `send-key` (typing into the shell and File Manager), mouse with QMP relative events (PS/2 path): cursor moved, dock icon click opened Files.
Both are emulated PS/2 devices. USB-only machines are not supported (no USB stack).

Framebuffer: 1280x720x32 via BGA on std-vga. Screenshots: `evidence/desktop.png`, `fm_*.png`, `mx_*.png`.

## Idle cost (measured)
Host CPU used by QEMU while the desktop sits idle, 15 s window: **v8.11 68.3 % -> v8.12 7.5 %** (idle frame skip, see architecture doc). TCG numbers; real hardware will differ, the ratio is what matters.
Frame time (60-frame `gbench`, TCG): v8.11 14/26/19 ms vs v8.12 12/19/14 ms - no regression.
