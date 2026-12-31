#include "kernel.h"

/* AHCI (SATA) driver, polling, one port, READ ONLY. Real laptops/desktops use AHCI (the legacy IDE ports 0x1F0 do not see their disk).
 * Writing is deliberately not implemented: the kernel must never modify a real disk (see ata.c safety lock). */
#define R32(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define PREG(o) R32(pbase + (o))
enum { P_CLB = 0x00, P_CLBU = 0x04, P_FB = 0x08, P_FBU = 0x0C, P_IS = 0x10, P_IE = 0x14, P_CMD = 0x18, P_TFD = 0x20, P_SIG = 0x24, P_SSTS = 0x28, P_SERR = 0x30, P_CI = 0x38 };

static uint64_t abar, pbase;
static uint32_t total;
static uint8_t *area, *bounce;           /* area: 4 KiB DMA frame (cmd list @0, FIS @1024, cmd table @1280); bounce: 64 KiB */
static bool ready;

static bool spin_clear(uint64_t reg, uint32_t mask) { for (int i = 0; i < 2000000; i++) if (!(R32(reg) & mask)) return true; return false; }

static bool port_stop(void) {
    PREG(P_CMD) &= ~1u;                                   /* ST = 0 */
    if (!spin_clear(pbase + P_CMD, 1u << 15)) return false;   /* CR */
    PREG(P_CMD) &= ~(1u << 4);                            /* FRE = 0 */
    return spin_clear(pbase + P_CMD, 1u << 14);           /* FR */
}
static bool port_start(void) {
    if (!spin_clear(pbase + P_TFD, 0x88)) return false;   /* BSY | DRQ */
    PREG(P_CMD) |= 1u << 4;
    PREG(P_CMD) |= 1u;
    return true;
}

/* one command through slot 0; data (if bytes>0) lands in `bounce` */
static bool run(uint8_t ata, uint64_t lba, uint32_t count, uint32_t bytes) {
    uint32_t *hdr = (uint32_t *)area;                     /* command header 0 */
    uint8_t *tbl = area + 1280;
    for (int i = 0; i < 1024 + 256 + 4; i++) if (i < 8) hdr[i] = 0;
    for (int i = 0; i < 0x90; i++) tbl[i] = 0;
    hdr[0] = 5u | ((bytes ? 1u : 0u) << 16);              /* CFL = 5 dwords, PRDTL */
    hdr[1] = 0;
    hdr[2] = (uint32_t)(uintptr_t)tbl; hdr[3] = 0;
    tbl[0] = 0x27; tbl[1] = 0x80; tbl[2] = ata; tbl[7] = 0x40;
    tbl[4] = (uint8_t)lba; tbl[5] = (uint8_t)(lba >> 8); tbl[6] = (uint8_t)(lba >> 16);
    tbl[8] = (uint8_t)(lba >> 24); tbl[9] = (uint8_t)(lba >> 32); tbl[10] = (uint8_t)(lba >> 40);
    tbl[12] = (uint8_t)count; tbl[13] = (uint8_t)(count >> 8);
    if (bytes) { uint32_t *prd = (uint32_t *)(tbl + 0x80); prd[0] = (uint32_t)(uintptr_t)bounce; prd[1] = 0; prd[2] = 0; prd[3] = bytes - 1; }
    PREG(P_IS) = 0xFFFFFFFFu; PREG(P_SERR) = 0xFFFFFFFFu;
    if (!spin_clear(pbase + P_TFD, 0x88)) return false;
    PREG(P_CI) = 1;
    for (int i = 0; i < 20000000; i++) {
        if (!(PREG(P_CI) & 1)) return !(PREG(P_IS) & (1u << 30)) && !(PREG(P_TFD) & 0x01);   /* TFES / ERR */
        if (PREG(P_IS) & (1u << 30)) return false;
    }
    return false;
}

bool ahci_init(void) {
    uint8_t b, s, f;
    if (!pci_find_class(0x01, 0x06, 0x01, &b, &s, &f)) return false;
    uint32_t bar = pci_read32(b, s, f, 0x24);
    if (bar & 1) return false;                            /* I/O BAR: not AHCI */
    if (((bar >> 1) & 3) == 2 && pci_read32(b, s, f, 0x28) != 0) return false;   /* 64-bit BAR above 4 GiB: not mapped */
    abar = bar & ~0xFull;
    if (!abar || abar > 0xFFFFE000ull) return false;
    pci_write32(b, s, f, 4, (pci_read32(b, s, f, 4) & 0xFFFF) | 6);    /* memory space + bus master */
    paging_mark_uncached(abar, 0x2000);
    R32(abar + 4) |= 1u << 31;                            /* GHC.AE */
    uint32_t pi = R32(abar + 0x0C);
    uint32_t fr = pmm_alloc_frame(), bo = pmm_alloc_contiguous(16);
    if (!fr || !bo) return false;
    area = (uint8_t *)(uintptr_t)fr; bounce = (uint8_t *)(uintptr_t)bo;
    for (int p = 0; p < 32; p++) {
        if (!(pi & (1u << p))) continue;
        pbase = abar + 0x100 + 0x80ull * (uint32_t)p;
        uint32_t ssts = PREG(P_SSTS);
        if ((ssts & 0xF) != 3 || ((ssts >> 8) & 0xF) != 1 || PREG(P_SIG) != 0x00000101u) continue;   /* a SATA disk, not ATAPI/empty */
        if (!port_stop()) continue;
        PREG(P_CLB) = fr; PREG(P_CLBU) = 0; PREG(P_FB) = fr + 1024; PREG(P_FBU) = 0; PREG(P_IE) = 0;
        if (!port_start()) continue;
        if (!run(0xEC, 0, 0, 512)) continue;              /* IDENTIFY */
        uint16_t *id = (uint16_t *)bounce;
        uint64_t n = ((uint32_t)id[61] << 16) | id[60];
        if (id[83] & (1u << 10)) n = (uint64_t)id[100] | ((uint64_t)id[101] << 16) | ((uint64_t)id[102] << 32);   /* LBA48 */
        if (!n) continue;
        total = n > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)n;
        ready = true;
        kprintf("[ahci] port %d: %u sectors (read-only)\n", p, total);
        return true;
    }
    return false;
}

uint32_t ahci_sectors(void) { return ready ? total : 0; }

bool ahci_read(uint32_t lba, uint32_t count, void *buf) {
    if (!ready || !count || lba + count > total) return false;
    uint8_t *d = buf;
    while (count) {
        uint32_t n = count > 128 ? 128 : count;
        if (!run(0x25, lba, n, n * 512)) return false;    /* READ DMA EXT */
        for (uint32_t i = 0; i < n * 512; i++) d[i] = bounce[i];
        d += n * 512; lba += n; count -= n;
    }
    return true;
}
