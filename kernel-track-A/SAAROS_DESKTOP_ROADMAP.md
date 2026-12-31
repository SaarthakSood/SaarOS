# SaarOS desktop roadmap and status (v0.8.8)

Single source of truth for the desktop work. Status words: **DONE** (built, tested in QEMU), **PARTIAL**, **PREPARED** (interface exists, no backend), **BLOCKED** (needs driver/kernel support).

## Architecture map
| Layer | Files | Notes |
|---|---|---|
| Design tokens | `include/theme.h`, `user/ui.h` | brand (runtime, from wallpaper: `th_acc*`/`HW_ACCENT`), semantic (`T_SUCCESS/WARNING/ERROR/INFO`), neutral (`T_SURFACE..T_FAINT`) |
| Compositor / dock / launcher / topbar | `src/gui.c` | one app slot + System/About windows; app windows up to 780x440 |
| System panels + tray + toast | `src/panels.c` | one frame, hit-list driven: mouse and keyboard share actions |
| Services (honest backends) | `src/services.c`, `src/notify.c`, `src/trash.c`, `include/system.h` | PCI inventory, status structs, clock/prefs, storage, display, notifications, Trash |
| Filesystem abstraction | `src/vfs.c` (+`vfs_rename/remove`), `src/fs.c` (+`fs_rename`) | SaarFS is flat: no directories |
| User-side kit | `user/ui.h` | buttons, cards, sidebar, dialogs, context menu, empty/error states, syscall wrappers |
| Apps | `user/files.c`, `user/settings.c`, `user/notepad.c` (opens a file passed from Files) | |
| New syscalls | 25 TRASH, 26 FSOP, 27 SVC, 28 NOTIFY, 29 LAUNCH, 30 ARG | no kernel pointers cross the boundary |
| New event | `EV_MOUSE_RIGHT` (6) | apps draw their own context menus |

## Status checklist
- [x] DONE File Manager: places (Disk, RAM disk, Trash), breadcrumb, search, sort (name/size), list + grid, context menus, status bar, storage bar, empty/error states
- [x] DONE File ops: open (text -> Notepad), new file, rename, copy, cut, paste (verified copy, 64 KiB limit), move to Trash, properties, show hidden
- [x] DONE Recoverable Trash: metadata index, restore, restore all, purge, empty (with confirmation), size shown, persists across reboot
- [x] DONE Notification service + centre (grouped by app, dismiss, clear all, unread badge, toast); posted by kernel and apps
- [x] DONE Date/Calendar panel (real RTC), 12/24 h, clock offset (persisted in `settings.cfg`)
- [x] DONE Storage panel (real ATA size, SaarFS usage, RAM disk, Trash)
- [x] DONE Quick Settings (Alt+Q) with 8 status tiles, keyboard navigation (Tab/arrows/Enter/Esc), tray in the top bar
- [x] DONE Settings hub: 14 categories fed by SYS_SVC; mouse speed, wallpaper, time, power are live controls
- [x] DONE Dock: Files + Trash tiles, running dots, Trash "has items" dot; launcher lists apps, panels, files; desktop menu extended
- [x] DONE Kernel self-tests for clock math, notifications, rename, Trash (26 new checks); `make test` passes incl. reboot persistence
- [~] PARTIAL Display panel: shows real mode/adapter; scaling fixed 100 %; brightness/refresh unsupported
- [~] PARTIAL Power: restart/shut down real; battery unknown
- [~] PREPARED Wi-Fi: `net_ops_t` backend interface + list/connect/password UI. Verified only with the dev test backend (`-append uitest-net`, labelled "not real")
- [~] PREPARED Bluetooth: `bt_ops_t` interface (same shape); UI shows honest unsupported state
- [ ] BLOCKED Network connectivity (no NIC driver/stack; adapter is detected via PCI), Wi-Fi, Bluetooth, USB device list/safe removal (no USB stack), Sound volume/devices (no audio driver), Battery (no ACPI), brightness, mode switching, airplane mode, night light, light theme
- [ ] NOT DONE Folders / Documents / Pictures / Recent (SaarFS has no directories; nothing fake is shown), window previews, dock context menu, shared window chrome for Calc/Notepad content (they keep their own content style), keyboard focus for the dock (use Alt+Space / Alt+F)

## Known limitations
- Files > 64 KiB cannot be copied (VFS file buffer); Notepad opens read-only above 4000 bytes so saving cannot truncate.
- SaarFS 31-char names, 64 entries (Trash entries count against it); Trash holds 32 items.
- If power fails between a trash rename and the index write, the data stays on disk as an orphan `.trash.<id>` (not lost, not listed).
- Quick Settings Settings button opens the matching Settings page; apps still run one at a time.

## Next steps (recommended order)
1. Directory support in SaarFS (then Documents/Downloads/... and New folder in Files).
2. PCI NIC driver (e1000) + minimal stack, then register a real `net_ops_t`.
3. ACPI (battery, power button) -> real power panel.
4. AC'97/HDA driver -> Sound panel gets volume and devices.
5. xHCI/UHCI USB -> USB panel device list.
6. Move Calc/Notepad content onto `user/ui.h`; add multi-app windows.

## Build / test
`make` (0 warnings) and `make test` (selftest + persistence). Dev option: `-append uitest-net` shows the Wi-Fi UI with a labelled fake backend.
