#include "kernel.h"
#include "port.h"

static uint32_t addr(uint8_t bus, uint8_t slot, uint8_t fn, uint8_t off) {
    return 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)slot << 11) | ((uint32_t)fn << 8) | (off & 0xFC);
}
uint32_t pci_read32(uint8_t bus, uint8_t slot, uint8_t fn, uint8_t off) { outl(0xCF8, addr(bus, slot, fn, off)); return inl(0xCFC); }
void pci_write32(uint8_t bus, uint8_t slot, uint8_t fn, uint8_t off, uint32_t v) { outl(0xCF8, addr(bus, slot, fn, off)); outl(0xCFC, v); }

bool pci_find(uint16_t vendor, uint16_t device, uint8_t *bus, uint8_t *slot, uint8_t *fn) {
    for (int b = 0; b < 256; b++)
        for (int s = 0; s < 32; s++)
            for (int f = 0; f < 8; f++) {
                uint32_t id = pci_read32((uint8_t)b, (uint8_t)s, (uint8_t)f, 0);
                if (id == 0xFFFFFFFFu) { if (f == 0) break; continue; }   /* no device (skip other functions) */
                if ((id & 0xFFFF) == vendor && (id >> 16) == device) { *bus = (uint8_t)b; *slot = (uint8_t)s; *fn = (uint8_t)f; return true; }
            }
    return false;
}

/* first device with this class/subclass/prog-if (e.g. 01/06/01 = AHCI SATA controller) */
bool pci_find_class(uint8_t cls, uint8_t sub, uint8_t prog, uint8_t *bus, uint8_t *slot, uint8_t *fn) {
    for (int b = 0; b < 256; b++)
        for (int s = 0; s < 32; s++)
            for (int f = 0; f < 8; f++) {
                uint32_t id = pci_read32((uint8_t)b, (uint8_t)s, (uint8_t)f, 0);
                if (id == 0xFFFFFFFFu) { if (f == 0) break; continue; }
                uint32_t c = pci_read32((uint8_t)b, (uint8_t)s, (uint8_t)f, 8);
                if ((uint8_t)(c >> 24) == cls && (uint8_t)(c >> 16) == sub && (uint8_t)(c >> 8) == prog) { *bus = (uint8_t)b; *slot = (uint8_t)s; *fn = (uint8_t)f; return true; }
            }
    return false;
}
