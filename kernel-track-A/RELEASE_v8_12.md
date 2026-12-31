# SaarOS v8.12 release notes (Boot Validation & Reliability)

Verification criteria met: zero build warnings; 291 passing check lines, 0 failing (`results/test_results.txt`, regenerate with `./tools/run_all_tests.sh`).

## Bugs found and fixed
1. Deleted files' disk space was never reused (allocator only grew at the end) - `fs_free_sectors` over-reported nothing, but the disk "filled up" while mostly empty. Fixed: gap-aware first-fit.
2. Overwriting a file rewrote its data in place: a crash mid-write could destroy the old content. Fixed: copy-on-write.
3. Every change rewrote all 8 table sectors: a power cut mid-write could corrupt the table. Fixed: single-sector entry commits. Verified by cutting power at every sector write of 6 operations.
4. A damaged table failed the mount, and the UI/shell then suggested `format`. Fixed: read-only mount, fsck, format refuses on an existing SaarFS.
5. `vfs_open` silently truncated files over 64 KiB (re-saving would lose the tail). Fixed: refused with FS_ERR_TOOBIG.
6. Kernel stack overflow silently corrupted memory (no guard page). Fixed + crash-tested.
7. Non-empty folders could not be renamed/moved. Fixed (disk and RAM).
8. Failures returned a bare -1. Fixed: precise error codes shown by the File Manager.
9. Idle desktop redrew the full screen every frame (68 % host CPU under QEMU). Fixed: 7.5 %.
Items 1-3 and 5 are design flaws found by audit and proven by the new tests; they were not crashes seen in a VM run.

## Added
File Manager 2.0 (multi-select, recursive copy/cut/paste/move/delete, multi-item ZIP create, ZIP extract with folders and DEFLATE, free-space/slot pre-checks, error dialogs, folder properties), `fsck`, `SYS_DIR` ops 4-13, crash-test hooks, test drivers.

## Known limitations
* **VirtualBox and real hardware not tested.** Only QEMU.
* QEMU `-vga cirrus/vmware/virtio`: no desktop (text mode). `-M q35`: no IDE disk.
* SaarFS: 64 entries total, 31-char paths, no spaces in names, no timestamps. ZIP entry names with spaces become `_`.
* ZIP create is STORE only. Extract: DEFLATE entries up to 64 KiB each; no encryption/ZIP64.
* RAM-disk files are capped at 64 KiB each.
* In-place overwrite fallback (disk nearly full) is not crash-safe for that file's content.
* Paste never replaces existing items (keeps both); there is no "replace" option yet. Marking uses Select mode / Space (no Ctrl-click, no rubber-band).
* Full-frame rendering when active (no dirty rectangles).
* Deleting a folder is permanent (Trash holds files only).
* A very long-running or hostile app can still stall the single-threaded desktop (unchanged).

## Next milestone (suggested)
SaarFS v2: bigger table + checksums + journal + `fsck --repair` and an in-place v1 -> v2 migration; replace-on-paste dialog; dirty-rectangle compositor; BGA-less video (VESA via GRUB framebuffer) for VirtualBox/cirrus/vmware; first real VirtualBox test.
