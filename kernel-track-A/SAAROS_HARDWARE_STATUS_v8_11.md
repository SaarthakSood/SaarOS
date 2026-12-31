# Hardware and connectivity status, v8.11

The Settings pages report detected hardware and driver state, rather than pretending a control is functional.

| Area | Current state | Missing work |
|---|---|---|
| Wired Ethernet | PCI adapter detection only | NIC driver, DMA/ring management, interrupt path, link handling, TCP/IP stack, DHCP/DNS |
| Wi-Fi | PCI class detection only | Chipset-specific driver, firmware, scan/authentication/association, IP networking |
| Bluetooth | Unsupported | USB/UART transport, HCI core, controller driver, L2CAP/GATT and pairing |
| Quick Share | Unavailable, stated on the Network page | Working Wi-Fi + Bluetooth transports, discovery, peer authentication, and file-transfer protocol |
| USB | Controller detection only | UHCI/EHCI/xHCI host-controller drivers and USB device enumeration |
| Audio | PCI detection only | Controller/codec driver and audio mixer/streaming |
| Battery | Not available | ACPI/SMBus/platform battery driver |
| Graphics | VBE BGA path | UEFI GOP and broader hardware GPU drivers |
| Storage | ATA PIO primary-master IDE | SATA/AHCI, NVMe, USB mass storage, robust journaling/repair |

The Wi-Fi test backend selected by the developer-only `uitest-net` boot argument is simulated test data. It is not a real wireless adapter and must not be used as evidence of connectivity.

Connectivity work should proceed in dependency order: a real supported NIC (for example, an emulated Intel E1000 for VM development) -> transmit/receive rings and interrupts -> Ethernet framing -> ARP/IPv4/ICMP/UDP/TCP -> DHCP/DNS -> Wi-Fi chipset/firmware and authentication -> Bluetooth HCI and higher layers -> Quick Share-compatible discovery and transfer. Each driver must be tested on a named emulated or physical device before Settings reports it as Ready.
