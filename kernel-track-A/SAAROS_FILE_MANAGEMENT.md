# SaarOS v8.11 file management

## Where files live

- **Disk**: persistent files on the IDE primary-master disk using SaarFS.
- **RAM disk**: temporary `ram/` storage. It is cleared on reboot.
- **Trash**: recoverable removal for items on the persistent SaarFS disk.

The file manager's **New** button opens the New File / New Folder menu. Right-click empty space for the same commands. Press `n` for a new file, `f` for a new folder, Backspace to go up one folder, and double-click a folder to open it. The breadcrumb shows the current path.

Files can be renamed, copied, cut, pasted, moved to Trash (Disk), or permanently removed (RAM disk). Non-empty folders cannot be renamed, moved to Trash, or removed yet. Folder copy/move is not implemented; copy and paste currently operate on individual files.

## File formats and extensions

SaarFS stores file contents as bytes and does not require a recognized extension. You can create/store arbitrary names such as `.txt`, `.doc`, `.docs`, `.docx`, `.xls`, `.xlsx`, `.xsl`, `.pptx`, `.pdf`, `.png`, `.zip`, `.exe`, `.dll`, `.elf`, or other extensions, subject to the filesystem's 31-character path limit. Names currently use printable ASCII without spaces or `/`.

The extension labels in File Manager are **type labels only**. They do not provide Microsoft Office, PDF, image, Windows PE, Linux ELF, or Android app runtimes. Text/source/data files open in Notepad; other formats are stored and shown as files but need a matching viewer/runtime before they can be opened. A stored `.exe` is not executable on SaarOS.

## ZIP

Right-click a regular file and choose **Compress to ZIP**. SaarOS creates a single-file `.zip` archive using the ZIP `STORE` method (no compression). Current limits: one file per archive, no directory archiving, no extraction/unzip UI, and the archive must fit the 64 KiB VFS file ceiling. The generated archive is a standard local-file + central-directory ZIP structure.

## Current storage limits

- Full file/folder path: 31 printable ASCII characters maximum.
- SaarFS metadata table: 64 entries shared by files and directories.
- RAM disk: 16 file slots and 16 directory slots.
- VFS file buffer: 64 KiB per open file.
- File bytes persist across reboot only on a mounted/formatted SaarFS disk. RAM disk content does not persist.

The new directory entries use previously unused metadata padding in the existing SaarFS entry layout. Existing regular-file entries use zero padding and remain readable without reformatting. Do not run `format yes` on a disk containing files you want to keep.
