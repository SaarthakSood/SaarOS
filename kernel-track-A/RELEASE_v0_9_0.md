# SaarOS 0.9.0 (release candidate)

Bootable BIOS ISO: `make release` -> `build/release/saaros_v0_9_0.iso` + `.sha256`.
GRUB menu: normal boot, or headless self-test (serial).

## What is in it
- x86_64 kernel written from scratch: paging, demand-paged VMM, preemptive scheduler, per-process address spaces, user mode apps.
- Desktop GUI with dirty-rectangle compositor (idle frames skipped), Files, Notepad, Calculator, Settings.
- SaarFS + VFS + ZIP; read-only external volumes (AHCI, NVMe, USB mass storage) under `ro/`.
- Drivers: PS/2, xHCI HID + mass storage (read-only), AHCI, NVMe, IDE, e1000, AC'97, ACPI tables (poweroff).
- Network stack: ARP, IPv4, ICMP echo, UDP, DHCP, DNS, TCP client.
- Linux static ELF compatibility (stage 2).

## Verified in QEMU (this release)
make test (selftest + persistence), test-e1000, test-net (DHCP + TCP echo to host), test-usb, test-ahci,
test-rodisk (3 configs), test-host; ISO scenarios boot, persist, damaged, compat, crash, linux, linux2, linux3.

## Not verified / known limits
- Real hardware: untested (QEMU only). Do not install over a real disk.
- DNS: no answer in the sandbox QEMU (no upstream resolver); parsing is host-tested only.
- ISO scenarios `files` and `multitask` need 1280x800 (dock click coordinates); not run at that size.
- ACPI battery unknown (-1). Audio untested on hardware. UEFI boot not re-run (needs OVMF).
- No Brave/Opera/Chromium: dynamic loader, TLS and graphics for Linux binaries are not built.
