# Boot SaarOS in a virtual machine

SaarOS v8.12 now has a GRUB/Multiboot 1 ISO build target (`make iso` or `make bootable`). It is intended as a **BIOS/Legacy boot ISO** for x86-64 virtual machines. It is not a UEFI/Secure Boot image. ISO generation and hypervisor boot must still be tested on a machine with GRUB PC tools and xorriso installed.

## Build the ISO

Requirements: GCC/binutils, Make, Python 3, GRUB PC tools (`grub-mkrescue`, `grub-pc-bin`, `grub-common`) and `xorriso`.

On Debian/Ubuntu:

```sh
sudo apt update
sudo apt install build-essential grub-common grub-pc-bin xorriso
make clean
make bootable
```

Output: `build/saaros_v0_9_0.iso`.

To run the ISO with QEMU and a separate persistent data disk:

```sh
make run-iso
```

`make run-iso` attaches `disk.img` as the primary IDE hard disk and the ISO as the optical drive. `disk.img` is created blank the first time. At the SaarOS shell, run `format yes` once to initialize SaarFS, then `gui` to open the desktop. **Formatting erases the attached disk's SaarFS metadata.**

## VirtualBox setup

1. Create a new **Other Linux (64-bit)** VM with at least 512 MiB RAM (1 GiB recommended).
2. In System, disable EFI and use the PIIX3 chipset. Keep the boot mode on BIOS/Legacy.
3. In Display, choose **VBoxVGA** if the VirtualBox version offers it, turn 3D acceleration off, and allocate ample video memory. SaarOS currently uses the Bochs/QEMU VBE BGA framebuffer path, not the modern VMSVGA path.
4. Under an IDE controller, attach a blank virtual hard disk as **Primary Master**. Attach `saaros_v0_9_0.iso` as the optical drive, preferably **Secondary Master**. The kernel's current ATA driver only probes the primary-master IDE disk.
5. Put Optical before Hard Disk in the boot order, start the VM, and at the shell run `format yes` once and then `gui`.

The VM disk and the boot ISO are separate: the ISO supplies the kernel/bootloader, while the attached IDE hard disk stores files. Keep a copy of the virtual disk before formatting it.

## Compatibility limits

- The boot path is GRUB **Multiboot 1** in BIOS mode. UEFI-only firmware and Secure Boot are not supported by this build.
- The current display backend expects a Bochs/QEMU VBE BGA-compatible adapter. QEMU standard VGA and VirtualBox VBoxVGA are the intended VM configurations. Other virtual graphics adapters may boot to text mode or fail to initialize the desktop.
- The ATA driver probes only the IDE primary-master device. SATA, NVMe and USB storage are not supported as the SaarFS system disk yet.
- The ISO/VirtualBox instructions describe the intended configuration. Run the VM smoke test on the target hypervisor before relying on it; this source package was compile-checked separately from the VM runtime test.
