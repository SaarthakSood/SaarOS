# SaarOS Dual Project (ONE zip, two tracks)

## Focus split
- Track B (linux-track-B/): 60%. Ubuntu/Linux kernel base + SaarOS desktop on top. Goal: boot on real laptop from USB.
- Track A (kernel-track-A/): 40%. Own SaarOS kernel (v8.13). Develops in VM. Keeps growing independently. Latest: AHCI/SATA read-only driver (make test-ahci).
- Long-term merge: when Track A kernel can run Ubuntu binaries (linux.c compat), swap the Linux kernel under the same desktop.

## Rules
1. Both projects ALWAYS stay inside this single zip.
2. Real-laptop safety: live USB only, read-only, never install to C/D/E, never touch bootloader/MBR/ESP.
   Track A kernel: ata_write() is OFF in every normal build. Writes need a build with TESTDISK=1 (VM tests only), a hypervisor AND an emulated IDE disk model (QEMU/VirtualBox/VMware). Release/ISO builds refuse TESTDISK=1.
   Track B: the desktop runs as the unprivileged user "saaros"; only saaros-romount (read-only mounts of validated partitions) runs as root.
3. Do not call the Linux base "Ubuntu" in the product name/logo (trademark). Keep GPL source with the zip.

## Track A (kernel-track-A/)
cd kernel-track-A && make test && make bootable   # needs gcc, qemu, grub-pc-bin, xorriso
See kernel-track-A/HANDOFF.md, AGENTS.md, LAPTOP_TEST.md.

## Track B (linux-track-B/)
sudo ./linux-track-B/tools/01_bootstrap.sh && sudo ./linux-track-B/tools/02_make_live_iso.sh
Status (2026-11-30): Track B ISO = BIOS + UEFI + SECURE BOOT, patched Ubuntu noble base (apt 2.8.4ubuntu0.1, HWE kernel 7.0.0-44), linux-firmware, signed shim/grub, diagnostics entry, tty2 shell. Desktop + native apps autostart (see Hosted desktop below).
Security notes (from ChatGPT research review): no snapd/GNOME/telemetry/sshd in image; no network services; the first image used the release-pocket apt + kernel 6.8.0-31 (outdated) - superseded. Other CVEs in that research (kernel TCP RCE, snapd, Fragnesia) were NOT individually verified; they are covered by taking current -updates/-security kernels, not by anything custom.
Rebuild the image regularly (new USNs): run 01_bootstrap.sh + 02_make_live_iso.sh again.
Hosted desktop (linux-track-B/hosted): the SaarOS desktop AND native apps (Files, Notepad, Calc, Settings, Hello) run as one Linux process. Apps are cooperative coroutines; their int 0x80 syscalls go to the real kernel syscall_handler. Files uses the real SaarFS/VFS code on a 64 MB disk IMAGE FILE in RAM ($SAAROS_HOME/disk.img) - never a real disk; nothing persists across reboots. Track A v11 (QEMU/OVMF, VERIFIED): NVMe read-only driver (src/nvme.c, only the READ opcode exists; `make test-nvme`, 512 B and 4096 B blocks); UEFI boot via GRUB-EFI multiboot with GOP framebuffer (800x600, GRUB gave 24 bpp, flip packs to 3 B/px; `make test-uefi`; 8x16 fallback font from DejaVu Sans Mono since UEFI has no VGA font). UNVERIFIED: real NVMe drives (PRP/queue quirks), real GOP modes (stride, >4 GiB framebuffers are rejected), UEFI keyboard (needs xHCI/USB, not done), UEFI text shell is serial-only (VGA text memory does not exist). Round v13 (container + QEMU, VERIFIED): read-only disks backend for the hosted desktop (linux-track-B/hosted/host_disks.c; spec = the 29-check test host_disks_test.c written by Antigravity, all PASS via `make disks-test`): partitions listed from sysfs, mounted ONLY after an explicit opt-in with MS_RDONLY|NOSUID|NODEV|NOEXEC and no journal replay (ext4 noload, xfs norecovery, btrfs nologreplay), tree readable as ro/<disk>/... through vfs.c (stat/readdir/open/read_at); every write/create/rename/delete path under ro/ is refused; `..`, symlinks and special files are blocked. HW_RODISK_* ids + svc_query 13 exist. NOT DONE (so the feature is not usable from the GUI yet): the Settings > Storage card with Mount/Unmount buttons (Files already opens `ro/...` when launched with that argument), a Files sidebar entry, VFS path limit of 31 chars applies to ro/ paths, and it has NEVER been run against a real or loop-mounted partition (only the mocked mount). Antigravity's own tree (SaarOS_12th_version.zip) did not build (host_disks.c missing, headers declared functions with no body); only its test file and rodisk header idea were reused. v12 content: Round v12 (QEMU/OVMF + container, VERIFIED unless marked): Track A: xHCI USB keyboard+mouse driver (src/xhci.c, root ports only, polling, software key repeat; `make test-usb` with PS/2 switched off; also works under UEFI/OVMF); paging_map_mmio() maps 64-bit BARs anywhere (OVMF puts them at 768 GiB) in a private PML4 slot 2 window; NVMe works under UEFI too; FIXED a hang on PCs without a PS/2 controller (mouse_init, system_reset). All of make test, test-ahci, test-nvme, test-uefi, test-usb were green. Track B: touchpad engine hosted/tpad.h (taps, two-finger tap = right click, two-finger drag = scroll sent as Up/Down, clickpad corner = right button, jump filter; 9 unit tests `make tpad-test` PASS, but NEVER run against a real or virtual evdev touchpad: no /dev/uinput here), wheel -> Up/Down, evdev key repeat 400/35 ms; KMS: internal panel first, SAAROS_MODE=WxH override, mode fallback when SETCRTC refuses, dirty-rectangle flush with whole-buffer fallback: UNVERIFIED (compiles, headless desktop and crash selftest still pass, but KMS code could not be run without a Linux guest/ISO rebuild). NOT done: keyboard layouts, resolution change at runtime, read-only disks in Files, BIOS/UEFI boot messages in Track B, ISO rebuild, linux.c compat. Crash containment (v10): SIGSEGV/SIGBUS/SIGFPE/SIGILL in an app (on an alternate signal stack, guard page under each app stack) and a 5 s no-yield watchdog (SIGALRM) kill only that app; the desktop shows the usual "stopped unexpectedly" notification. Limit: apps still share the desktop address space, so an app that scribbles over desktop memory without faulting, or faults inside a syscall mid-update, is not covered. A fault inside the desktop itself is not hidden (systemd restarts it).
Display: DRM/KMS dumb buffer (works on i915/amdgpu/nouveau/bochs/simpledrm); fbdev is only a fallback (fbdev emulation did NOT update the screen in QEMU). Service waits for udev settle; if the GPU driver is swapped at boot (simpledrm -> bochs-drm) the app exits and systemd restarts it.
VERIFIED in QEMU/OVMF Secure Boot (TCG, ~4 fps): desktop draws live; a QMP absolute-tablet click on the Files dock icon launched Files and it rendered. Heartbeat + input-device lines are in the journal (saaros-diag shows them).
VERIFIED (container, no QEMU): SAAROS_SELFTEST=1 ./saaros-desktop runs 6 crash/hang tests, all PASS; headless desktop + Files/Notepad launch still work. Also VERIFIED (QEMU, QMP): keyboard typing into Notepad via evdev. Files "New" button fixed (HW_ACCENT was missing in the shim).
NOT verified: touchpad handling (new code: ABS finger -> relative motion, tap-to-click, BTN_TOUCH no longer = click on touchpads; I2C-HID touchpads untested), Settings/Calc interaction in the ISO, real hardware (frame rate, GPU modeset, WiFi). Key autorepeat uses the Linux default rate.
Real-hardware bring-up: boot USB (UEFI, Secure Boot may stay ON). Desktop dead? Ctrl+Alt+F2 = root recovery shell on tty2 (boot with saaros.noshell to disable it), run saaros-diag and photograph the output. Or boot the "Diagnostics" menu entry.
Safety: live USB only, read-only; kernel params noresume; no swap; never install to C/D/E.
Host needs: grub-pc-bin grub-efi-amd64-bin xorriso mtools dosfstools squashfs-tools debootstrap.
Build desktop: cd linux-track-B/hosted && make ; headless test: SAAROS_HEADLESS=40 ./saaros-desktop (writes /tmp/saaros_frame.ppm).
Next (Track B, 60%): (0) rerun crash selftest + a real app crash inside QEMU; (1) real-hardware test (spare desktop): send saaros-diag + photo; (2) keyboard + Notepad/Settings test; (3) touchpad (I2C-HID/ABS) handling; (4) Phase 4 idea: own browser on Chromium engine (Qt WebEngine/CEF), needs window-system integration.
Next (Track A, 40%): UEFI/GOP boot, NVMe read-only, USB (xHCI) HID, linux.c compat for Ubuntu binaries. Done: AHCI read-only (make test-ahci, QEMU-verified).

## Laptop needed to decide drivers
Brand + model: (fill in)   UEFI or Legacy: (fill in)   BitLocker: (yes/no, save recovery key first)

## Wayland (Track B, v0.9.4)
The hosted desktop contains its own Wayland compositor (linux-track-B/hosted/wlhost.c, libwayland-server + xkbcommon). Linux Wayland apps open as normal SaarOS windows (title bar, dock, focus, snapping, maximize, desktops). Dock "Office" starts LibreOffice this way (saaros-office-embedded); if the server or script is missing it falls back to the old cage kiosk. Old path: SAAROS_OFFICE_KIOSK=1; disable Wayland: SAAROS_WAYLAND=0.
VERIFIED (container, headless frames): weston-simple-shm; gtk3-widget-factory (click, typing, combo popup inside the window, no GTK title bar); LibreOffice start centre and Writer (typing, Home, Delete); wev shows correct keysyms for Del/Home/End/PgUp/PgDn/F1-F12; crash selftest, tpad-test, disks-test pass.
Protocols: wl_compositor, wl_shm, xdg-shell (toplevel + popup), xdg-decoration (server side), wl_seat v7 (pointer + keyboard, US keymap), wl_output, wl_data_device (clipboard).
NOT verified: real hardware speed, copy-paste, close/force-close, 4 windows at once, saving/opening files in LibreOffice. LibreOffice draws its own header bar (double title bar). gtk3-widget-factory entries ignored Delete (cause unknown; LibreOffice worked).
Limits: no subsurfaces, no GPU buffers, no touch/drag-and-drop, wheel = Up/Down, max 4 windows (shared with native apps), US keymap only, popups stay inside their window, non-ASCII titles shown as '-'.
Build needs libwayland-dev libxkbcommon-dev wayland-protocols: `make` now FAILS without them; `make WAYLAND=off` is the deliberate no-Wayland build (rejected by tools/check_release.sh). Test aids: SAAROS_TYPE="seconds:text" (typed after the first Wayland window appears), SAAROS_CLICKS, SAAROS_WL_DEBUG=1.
v0.9.4 also: launcher dims the whole screen and lists 10 items; Wayland windows sit between the top bar and the dock.

## Release (ISO in parts, one launcher)
Build: tools/01_bootstrap.sh <dir> (rootfs: Ubuntu noble + HWE kernel + firmware + LibreOffice), tools/02_make_live_iso.sh <dir> (ISO), tools/03_split_release.sh <iso> 0.9.4 <out> (numbered parts + SHA256SUMS + saaros-run.sh, and a stitch proof).
Run (one folder with saaros-run.sh, SHA256SUMS and ALL parts): ./saaros-run.sh 4096 4   (RAM in MB, CPUs). It checks every part, joins them in order, verifies the ISO hash, then starts QEMU (KVM if allowed, USB tablet mouse, virtio-vga). Env: SAAROS_UEFI=1, SAAROS_TCG=1, SAAROS_VIDEO=std, SAAROS_FULLSCREEN=1, SAAROS_CHECK_ONLY=1.



## Recovery pass (v0.9.4 -> recovery, 2026-12-10)
See HANDOFF.md, AUDIT_REPORT.md, REGRESSION_REPORT.md, BUILD_STATUS.md, NEXT_STEPS.md, AGENTS.md at the root. Nothing here was boot-tested: QEMU was not used.
