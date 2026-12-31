# SaarOS on real laptop - SAFE procedure
Disk lock: ata_write() always returns false in normal builds (and on any real disk model). It can only write in a TESTDISK=1 build, with a hypervisor present and an emulated IDE disk. SaarOS cannot modify any laptop disk.
Run from USB only. Do NOT install to E:. Do NOT touch bootloader/MBR/ESP.
Known limits on real PC: BIOS/Legacy (CSM) only; no UEFI; GPU driver = Bochs/BGA only -> text shell, no desktop; ATA IDE only (no AHCI/NVMe) -> no disk; no USB stack -> internal PS/2 keyboard only if firmware emulates it.
1. Write ISO to USB: Rufus (DD Image mode) or balenaEtcher. Use an empty pendrive.
2. Reboot, one-time boot menu (F12/Esc/F9), choose the USB (Legacy/CSM entry).
3. Power off + remove USB = back to normal Windows. Nothing was changed.
