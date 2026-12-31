# SaarOS audit report (recovery pass on v0.9.4 source, 2026-12-10)
Source: `SaarOS_Dual_v0_9_4_source.zip`, sha256 `6fcddd2b381e10af3fc7228f6af18d17b6b4b3161accc0aaaa80a2a7a5cccbd1`. Original untouched; work done in a copy.
Method: read the source, build, run host tests. **No QEMU, no boot, no real hardware.** Historical progress reports were treated as leads only.

## Findings, verified against the source
| ID | Sev | Finding | Verdict | Where |
|---|---|---|---|---|
| C1 | Critical | Desktop session ran as root (no `User=`; tty1/tty2/ttyS0 autologin root) | CONFIRMED, fixed in source | `saaros-desktop.service`, getty drop-ins |
| C2 | High | Track B wallpapers: `wall_count = 0` stub | CONFIRMED, fixed | `hosted/host.c`, `hosted/Makefile` |
| C3 | High | Makefile silently builds without Wayland | CONFIRMED (reproduced: 531,672 B binary, no libwayland), fixed | `hosted/Makefile` |
| C4 | High | ISO does not stage the fresh binary | CONFIRMED (overlay held a committed copy; nothing rebuilt/checked it). Hashes were equal at audit time, so no known mismatch | `02_make_live_iso.sh` |
| C5 | High | `ata_write()` authorised by hypervisor bit alone | CONFIRMED, fixed | `kernel-track-A/src/ata.c` |
| C6 | Medium | `test-host` hid failures behind `\| tail -1` | CONFIRMED as a design flaw; no test was failing | `kernel-track-A/Makefile` |
| R1 | Medium | Runtime resolution switching incomplete (Track A) | RECLASSIFIED: limitation, not a bug. `gfx_set_mode()` works only on the Bochs/QEMU/VBox VBE adapter; returns false on UEFI GOP, real hardware and hosted. Track B only has a start-up override (`SAAROS_MODE`). Documented, not changed | `src/gfx.c`, `src/gui.c` |
| R2 | Medium | No SHA256SUMS in release | PARTLY NOT APPLICABLE: `03_split_release.sh` already wrote one (ISO + parts). Gap was launcher not covered and no verification of the written manifest; fixed | `03_split_release.sh` |

## New issues found
- N1 Desktop needs root-only operations (read-only `mount()`); solved with a socket-activated helper (see REGRESSION_REPORT).
- N2 Root recovery shells on tty2 / ttyS0 exist in every boot entry. Kept by decision (bring-up workflow), now documented and switchable with `saaros.noshell`. **Residual risk: physical-access root.**
- N3 Both Makefiles compile with `-w` (Track B kernel sources) / have 2 pre-existing `-Wmisleading-indentation` warnings in `gui.c:1269,1275`. Not changed.
- N4 Prebuilt binary was committed in two places. Overlay copy removed; ISO now stages the build.
- N5 Host tests wrote fixed `/tmp/saaros_*` names; the new runner uses `build/host-tests`.
- N6 Root README referenced files that live in `kernel-track-A/`; docs now at root.
- N7 `host_disks.c host_ro_readdir`: `snprintf(names[n], 32, "%s", e->d_name)` can truncate (compiler warning). Not changed.
- N8 `make test*` QEMU targets now need `TESTDISK=1` (they write to a test image).
