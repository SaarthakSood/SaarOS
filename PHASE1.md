# Phase 1 (v0.12.0): build health, core apps, persistence
Done and tested:
1. Track B `make WAYLAND=off` builds (decls moved before use in host.c); `-w` removed from CF (21 warnings left, mostly style; the deliberate crash-test apps are pragma-silenced). Full Wayland build: `SAAROS_BUILDINFO=1 ./saaros-desktop` -> wayland=1. Rust `libm` is vendored (`rust-backends/vendor`, `.cargo/config.toml`) so `--offline` works.
2. Rust backends:
   - saar_fm: `kernel-track-A/src/fm_bridge.c` = SaarVfsOps over SaarFS/ram/ro. SVC 15 = recursive glob/substring search; Files (`user/files.c deep_search`) shows matches in sub-folders. Both tracks (hosted SRC has fm_bridge).
   - saar_calc: Track A kernel now links the no_std staticlib (`rustglue.c`: alloc/panic/mem glue; SVC 14 wraps the call in fxsave/fxrstor because Rust uses XMM). `make TESTDISK=1 test` checks calc (14, 1028) and fm glob search on the bare-metal kernel.
3. Persistence:
   - Track B: `saaros-data.service` + `/usr/local/sbin/saaros-data` mount an ext4 volume labelled SAAROSDATA and bind it over /tmp/saaros-home (SaarFS image: theme.cfg, wall.cfg), /tmp/saaros-brave, /var/lib/flatpak. No volume or fsck error -> RAM (old behaviour). `saaros-data-setup` adds the partition in FREE SPACE of the boot USB only (refuses internal disks). QEMU: `saaros-run.sh` attaches sparse `saaros-data.img` (serial SAARDATA; formatted only when blank). Loop-device test passed.
   - Track A: MBR partition window in ata.c (type 0x53), `disks` / `install yes` shell commands, installer only on a completely blank VIRTUAL disk (write lock unchanged: AHCI/NVMe still read-only, release builds never write). `make TESTDISK=1 test-install` passes.
   - ISO: `make iso` checks mtools/xorriso/grub-pc-bin/grub-efi-amd64-bin and verifies BIOS + UEFI El Torito images; `make TESTDISK=1 test-uefi` passes (test-uefi no longer needs the release guard).
Not done / next: write path for AHCI/NVMe (real-hardware install), GUI installer front-end, running the Track B persistence on a real ISO build (needs 01/02 scripts on a build host), saar_fm for copy/move in Files UI.
