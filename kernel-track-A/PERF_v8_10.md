# v8.10 perf pass (QEMU TCG, 1280x720, `make test` + `-append gbench`)
| item | before | after |
|---|---|---|
| idle desktop frame | 38.2 ms | 13.5 ms |
| launcher-open frame | 60.8 ms | 21.8 ms |
| gfx_flip (idle) | 21.1 ms | 2.2 ms (delta flip) |
| build_blur | 503 ms | 32 ms |
| jpeg decode (1440x1080) | 200 ms | 101 ms |
| post_wall | 21.5 ms | 7 ms |
| wallpaper switch total | ~700 ms | ~180 ms |
Verified byte-identical vs old code on host: JPEG (10 wallpapers + subsampling/gray/fuzz), scaler (3 modes, up/down), blur, post_wall, blend.
Rollback: CONFIG_GFX_DELTA_FLIP 0 in include/config.h. Bench: `qemu ... -append gbench`.
Numbers are TCG-emulated; real-HW gain is expected larger for flip (VRAM writes).


## v8.11 changes
No performance numbers were collected for the file manager/VFS changes. QEMU was not installed in the build environment, so there is no before/after boot or GUI frame measurement. Re-run the existing `gbench` flow after the runtime test gate is available.
