# Agent rules for SaarOS (root)
Two tracks, both stay in ONE zip: `kernel-track-A/` (own x86-64 kernel, 40%) and `linux-track-B/` (Ubuntu-based live desktop, 60%). Track A rules also in `kernel-track-A/AGENTS.md`.
1. Never modify physical disks. Never format C: or D:. Never overwrite the host bootloader. Test storage only on disposable virtual disks.
2. Do not install QEMU unless the owner changes that. Do not claim runtime behaviour that was not run. Use the status words in BUILD_STATUS.md.
3. Work on a copy of the archive; keep the original. Small targeted changes; no unrelated edits.
4. Track A `ata_write()` stays locked (src/ata.c). Never weaken it. Release/ISO builds must not use `TESTDISK=1`.
5. The Track B desktop must stay unprivileged (`User=saaros`). Any new privileged operation goes into a small, validated helper, not into the desktop.
6. Release builds need Wayland: `make` must fail without it; `tools/check_release.sh` must pass before an ISO is built.
7. Never hide test exit codes behind pipes. Run `tools/run_host_tests.sh all` (Track A) and the Track B unit tests after every change.
8. Update HANDOFF.md, BUILD_STATUS.md and REGRESSION_REPORT.md with every significant change.

- Theme: colours come from th_pal / T_* / UI_ACC (follow wallpaper). Do not hardcode surface colours in new apps; semantic colours (T_SUCCESS/T_WARNING/T_DANGER) stay fixed. Run `make test-host` (theme test) after touching theme_engine.c.
