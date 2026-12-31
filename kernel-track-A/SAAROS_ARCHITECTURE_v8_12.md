# SaarOS v8.12 architecture notes: SaarFS reliability, File Manager 2.0, boot tests

## SaarFS (on-disk format unchanged, v8.11 images mount as-is)
Sector 0 superblock `SAARFS01`; sectors 1-8: 64 entries x 64 bytes (`name[32] start size cap used pad[4]`); data from sector 9. Folders are
entries with `pad[0] = 0x44524952`; files are one contiguous extent; nested paths live in the 31-char name.

What changed (all in `src/fs.c`):
* **One entry = one sector write.** Every metadata change touches exactly one table entry and writes only that 512-byte sector (was: rewrite all 8 table sectors).
  A power cut can no longer leave a half-written table.
* **Copy-on-write file data.** Overwrite writes a new extent first, then switches the entry. Interrupted write = old file intact. If the disk has no room for a second extent
  the old extent is reused in place (counted in `fs_stat_inplace`, **not** crash-safe for the file's content; metadata stays valid).
* **Real free space.** Free space = gaps between extents (first-fit allocator). v8.11 only ever grew at the end, so deleted files in the middle leaked their space.
* **Integrity check** `fs_check()` (shell: `fsck`, read-only): bad names, duplicates, orphans, bad extents, overlapping extents.
* **Damaged volume policy.** Mount runs the check; errors => state `FS_STATE_DAMAGED`, mounted **read-only**, boot log says "do not format", and `format yes` refuses on any disk that already holds a SaarFS (`format force` to wipe).
* **Error codes** (`FS_ERR_*`, `fs_strerror`) instead of bare -1: no space, table full (64), name too long, not empty, read-only, ...
* **Folder trees:** `fs_rename` on a non-empty folder = create new folders, rename each file (atomic each), remove old folders last. A power cut leaves a valid, unfinished move, never lost files.
* **Streaming API** (`fs_read_at`, `fs_wopen/fs_wwrite/fs_wclose`) and `fs_copy` (any size, no RAM buffer, new extent committed last).

Limits kept on purpose (format compatibility): 64 entries total (files + folders), 31-character paths, names without spaces, no timestamps. A larger table needs a v2 format + migration tool (next milestone).

## VFS (`src/vfs.c`)
`vfs_copy` / `vfs_move` / `vfs_remove_tree` / `vfs_tree_stat` work on files and whole folder trees, disk and RAM disk, across both. They pre-check names, entry count and free space,
and a copy that still fails midway removes its partial result. `vfs_open` now refuses files > 64 KiB instead of silently truncating them (and later re-saving the truncated bytes).
RAM-disk folders with content can now be renamed/moved.

## ZIP (`src/zip.c`)
Create: STORE (no compression), many files + folders, any size on disk, archive never includes itself. Extract: STORE and DEFLATE (own inflate; entries <= 64 KiB when deflated), folders restored,
implicit parent folders created, CRC32 verified **before** a file is written, all-or-nothing (failure removes the new folder). Refused with a precise error: `..`/absolute/drive paths, encryption, ZIP64, multi-disk, other methods, names > 31 chars.
Spaces/non-ASCII in entry names become `_` (SaarFS cannot store them). 400 randomly corrupted archives were fed to it under ASan/UBSan: no crash, no leftovers.

## File Manager 2.0 (`user/files.c`, ring 3)
Select mode / Space / `a` to mark many items; Copy, Cut, Paste, Delete, Compress (`z`), Extract (`u`) act on the marked set. Folders are recursive everywhere.
Paste never overwrites silently (`name_copy`, `name_copy2`...). Before a copy it checks free space and free slots and says "Needs 2.1 MB, only 300 KB free". Deleting folders is permanent and asks first; files on the disk still go to the Trash.
Folder properties show file/folder counts and total size. Sidebar shows items used (n of 64); status bar shows free space; a read-only volume is flagged.
Arbitrary extensions are stored as bytes; no runtime is implied.
New syscalls: `SYS_DIR` ops 4-13 (copy, move, remove tree, tree stat, last error, error text, fs info, fsck, zip create, zip extract), pointers validated like the existing ones.

## Boot hardening
* Kernel stack guard page: the 32 KiB boot stack sat in `.bss` with nothing below it; overflow silently corrupted memory. `paging_guard_stack()` splits the 2 MiB page and unmaps the lowest stack page; overflow => double fault on its own IST stack, reported as `KERNEL STACK OVERFLOW`.
* Crash tests (`crashtest=pf|gp|ud|div|df|so` on the kernel command line): each must print a readable report and halt (no triple-fault reboot). 6/6.

## GUI idle skip
`gui_frame` used to redraw and flip the full screen every frame forever. Now, after 1.5 s without pointer, key, notification or app-syscall activity, a full redraw happens every 250 ms (clock/uptime/toasts) instead of every ~10-14 ms.
Any input or any syscall other than tick/sleep/event/text-width restores full rate (`gui_mark_dirty`). Counter `idle frames skipped` appears in `[perf]` output.
Not done: dirty-rectangle rendering (compositor redraws everything when it does draw). Measure first: a full frame is 11-14 ms under TCG, so rectangles are the next step if real hardware is slow.

## Test map
| Suite | File | Checks |
|---|---|---|
| v8.11 VFS host tests | tests/host_fs_test.c | 22 |
| SaarFS power-cut at every sector write (6 operations), 6000-op fuzz vs model, disk/table full, names, damaged tables, v8.11 image | tests/host_fs_stress.c, tests/golden_gen.c | 28 + 6 |
| VFS trees + ZIP (Python-made STORE/DEFLATE archives, hostile archives, 400-case corruption fuzz), ASan+UBSan | tests/host_vfs_zip_test.c, tests/golden/*.zip | 37 |
| Kernel selftest in QEMU (real ATA disk) + reboot persistence | src/selftest.c | 137 OK + persist |
| GRUB ISO boot/GUI/File Manager/persistence/damaged disk/v8.11 image/crash/hardware matrix | tests/vm_drive.py | 14+6+11+7+6+5+12 (+7 matrix rows) |
The File Manager GUI test drives real keyboard/mouse, then decodes the resulting disk image **on the host with independent code** and unzips the kernel-made archive with Python's zipfile.
