# External stress test (run by the owner in a separate account, 2026-12-11) and what was done about it
Test ran on a disposable copy of the recovery source (`TESTDISK=1` build, 16 MiB disk image, QEMU headless). Original tree untouched; cleanup verified by the tester (362 source files hash-identical, same kernel SHA-256 on rebuild).

| Result reported | Checked against source | Action |
|---|---|---|
| Track A 5/5 PASS (write, read-back, exact match, `../` rejected, 69-char name rejected) | Matches `tests/fs_names_test.c` (new) | none; behaviour confirmed |
| Delete/overwrite probe FAIL "create disposable sentinel" (33-char file name) | `fs.c`: entry name is `char[32]`, `name_ok()` allows <= 31. `name_check()` runs before every `memcpy` into the table | **Test defect, not an OS bug.** New host test proves 31 ok / 32 and 33 rejected, overwrite returns the new content, delete works and double delete fails cleanly, `fs_check` stays clean. The probe needs a name <= 31 chars |
| Track B integrity: symlink gap reproduced | True: my manifest hashed regular files only | **Fixed**: manifests now also record symlinks (target) and directories |
| Deletion simulator: 7 of 8 detected, empty-directory removal not | True for the old checker | **Fixed**: directory manifest detects removed and added directories, including empty ones |
| Ransomware-impact sim 8/8 PASS, 0 host files touched | - | none |
| Stress app needed a patched dock (no dynamic launcher) | True: the dock is a compiled-in array | Unchanged. A runtime app registry is a separate feature (NEXT_STEPS) |

New regression tests: `kernel-track-A/tests/fs_names_test.c` (in `tools/run_host_tests.sh`, now 28/28), `linux-track-B/tools/test_integrity.sh` (12 tamper cases + clean tree: swapped binary/helper, unit edited, dropped file, deleted file, file->symlink, new symlink, retargeted symlink, removed symlink, removed empty dir, new dir, deleted manifest).
Honest limits: the integrity manifests sit in the same filesystem as the checker, so root-level malware can rewrite them; the checker itself is not self-verified. Track B scripts were run on a Linux host, not inside SaarOS.
