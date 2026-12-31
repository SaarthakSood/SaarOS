#include "kernel.h"

/* NVMe driver, polling, one namespace (NSID 1), READ ONLY. Most laptops ship NVMe, not AHCI.
 * Safety: the only I/O opcode this file ever puts in a queue is READ (0x02). There is no write/flush/trim/format code path.
 * Admin opcodes used: IDENTIFY, CREATE IO CQ, CREATE IO SQ. */
#define R32(o) (*(volatile uint32_t *)(uintptr_t)(base + (o)))
#define R64(o) (*(volatile uint64_t *)(uintptr_t)(base + (o)))
enum { NV_CAP = 0x00, NV_CC = 0x14, NV_CSTS = 0x1C, NV_AQA = 0x24, NV_ASQ = 0x28, NV_ACQ = 0x30 };
enum { OP_ADM_DELETE_SQ_UNUSED = 0x00, OP_ADM_CREATE_SQ = 0x01, OP_ADM_CREATE_CQ = 0x05, OP_ADM_IDENTIFY = 0x06, OP_IO_READ = 0x02 };
#define QD 16u

static uint64_t base;
static uint32_t dstrd, total, bs_shift;
static uint8_t *asq, *acq, *isq, *icq, *bounce, *plist, *idbuf;
static uint32_t atail, ahead, itail, ihead; static uint8_t aphase = 1, iphase = 1;
static uint16_t cid_next = 1;
static bool ready;

static void mb(void) { __asm__ volatile("mfence" ::: "memory"); }
static void zero(void *p, uint32_t n) { uint8_t *b = p; for (uint32_t i = 0; i < n; i++) b[i] = 0; }
static void db(uint32_t idx, uint32_t v) { R32(0x1000 + idx * (4u << dstrd)) = v; }
static bool wait_rdy(uint32_t want, uint32_t to500ms) {
    for (uint64_t i = 0; i < (uint64_t)(to500ms + 1) * 30000000ull; i++) if ((R32(NV_CSTS) & 1u) == want) return true;
    return false;
}

/* submit one 64-byte command and poll for its completion; returns status (0 = success), 0xFFFF = timeout */
static uint32_t submit(bool admin, uint32_t opc, uint32_t nsid, uint64_t prp1, uint64_t prp2, uint32_t d10, uint32_t d11, uint32_t d12) {
    uint8_t *sq = admin ? asq : isq, *cq = admin ? acq : icq;
    uint32_t *tail = admin ? &atail : &itail, *head = admin ? &ahead : &ihead; uint8_t *phase = admin ? &aphase : &iphase;
    uint16_t cid = cid_next++; if (!cid_next) cid_next = 1;
    uint32_t *c = (uint32_t *)(sq + *tail * 64u);
    for (int i = 0; i < 16; i++) c[i] = 0;
    c[0] = opc | ((uint32_t)cid << 16); c[1] = nsid;
    c[6] = (uint32_t)prp1; c[7] = (uint32_t)(prp1 >> 32); c[8] = (uint32_t)prp2; c[9] = (uint32_t)(prp2 >> 32);
    c[10] = d10; c[11] = d11; c[12] = d12;
    mb();
    *tail = (*tail + 1) % QD;
    db(admin ? 0 : 2, *tail);
    volatile uint32_t *e = (volatile uint32_t *)(cq + *head * 16u);
    for (uint64_t i = 0; i < 400000000ull; i++) {
        uint32_t d3 = e[3];
        if (((d3 >> 16) & 1u) == *phase) {
            uint32_t st = (d3 >> 17) & 0x7FFF;
            *head = (*head + 1) % QD; if (*head == 0) *phase ^= 1;
            db(admin ? 1 : 3, *head);
            return st;
        }
    }
    return 0xFFFF;
}

bool nvme_init(void) {
    uint8_t b, s, f;
    if (!pci_find_class(0x01, 0x08, 0x02, &b, &s, &f)) return false;
    uint32_t bar = pci_read32(b, s, f, 0x10);
    if (bar & 1) return false;
    uint64_t phys = bar & ~0xFull;
    if (((bar >> 1) & 3) == 2) phys |= (uint64_t)pci_read32(b, s, f, 0x14) << 32;
    if (!phys || !(base = paging_map_mmio(phys, 0x4000))) return false;           /* also handles BARs above 4 GiB */
    pci_write32(b, s, f, 4, (pci_read32(b, s, f, 4) & 0xFFFF) | 6);               /* memory space + bus master */
    uint64_t cap = R64(NV_CAP);
    dstrd = (uint32_t)(cap >> 32) & 0xF;
    uint32_t to = (uint32_t)(cap >> 24) & 0xFF;
    if (!((cap >> 37) & 1)) return false;                                         /* NVM command set required */
    if ((((cap >> 48) & 0xF) > 0)) return false;                                  /* controller needs pages > 4 KiB: unsupported */
    uint32_t a[8];
    for (int i = 0; i < 8; i++) { a[i] = pmm_alloc_frame(); if (!a[i]) return false; zero((void *)(uintptr_t)a[i], 4096); }
    uint32_t bo = pmm_alloc_contiguous(16); if (!bo) return false;
    asq = (uint8_t *)(uintptr_t)a[0]; acq = (uint8_t *)(uintptr_t)a[1]; isq = (uint8_t *)(uintptr_t)a[2]; icq = (uint8_t *)(uintptr_t)a[3];
    plist = (uint8_t *)(uintptr_t)a[4]; idbuf = (uint8_t *)(uintptr_t)a[5]; bounce = (uint8_t *)(uintptr_t)bo;
    R32(NV_CC) = 0;                                                               /* disable */
    if (!wait_rdy(0, to)) return false;
    R32(NV_AQA) = ((QD - 1) << 16) | (QD - 1);
    R64(NV_ASQ) = a[0]; R64(NV_ACQ) = a[1];
    R32(0x0C) = 0xFFFFFFFFu;                                                      /* INTMS: mask everything, we poll */
    R32(NV_CC) = 1u | (6u << 16) | (4u << 20);                                    /* EN, 64-byte SQE, 16-byte CQE, 4 KiB pages, NVM cmd set */
    if (!wait_rdy(1, to)) return false;
    if (submit(true, OP_ADM_CREATE_CQ, 0, a[3], 0, ((QD - 1) << 16) | 1u, 1u, 0)) return false;          /* IO CQ 1, physically contiguous */
    if (submit(true, OP_ADM_CREATE_SQ, 0, a[2], 0, ((QD - 1) << 16) | 1u, (1u << 16) | 1u, 0)) return false;   /* IO SQ 1 -> CQ 1 */
    if (submit(true, OP_ADM_IDENTIFY, 1, a[5], 0, 0, 0, 0)) return false;         /* namespace 1 */
    uint8_t *id = idbuf;
    uint64_t nsze = *(uint64_t *)id;
    uint32_t flbas = id[26] & 0xF;
    uint32_t lbaf = *(uint32_t *)(id + 128 + 4 * flbas);
    uint32_t lbads = (lbaf >> 16) & 0xFF, ms = lbaf & 0xFFFF;
    if (!nsze || lbads < 9 || lbads > 12 || ms) return false;                     /* need 512..4096-byte blocks without metadata */
    bs_shift = lbads;
    uint64_t n512 = (nsze << lbads) >> 9;
    total = n512 > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)n512;
    ready = true;
    kprintf("[nvme] ns 1: %u sectors, %u-byte blocks (read-only)\n", total, 1u << lbads);
    return true;
}

uint32_t nvme_sectors(void) { return ready ? total : 0; }

/* read `count` 512-byte sectors starting at 512-byte sector `lba` */
bool nvme_read(uint32_t lba, uint32_t count, void *buf) {
    if (!ready || !count || lba + count > total) return false;
    uint8_t *d = buf; uint32_t bsz = 1u << bs_shift, per = bsz / 512;
    while (count) {
        uint32_t first = lba / per, skip = lba % per;                             /* device block index + sectors to skip inside it */
        uint32_t want = skip + count, blocks = (want + per - 1) / per, maxb = 65536u / bsz;
        if (blocks > maxb) blocks = maxb;
        uint32_t bytes = blocks * bsz, pages = (bytes + 4095) / 4096;
        uint64_t prp2 = 0;
        if (pages == 2) prp2 = (uint64_t)(uintptr_t)bounce + 4096;
        else if (pages > 2) { uint64_t *l = (uint64_t *)plist; for (uint32_t i = 1; i < pages; i++) l[i - 1] = (uint64_t)(uintptr_t)bounce + 4096ull * i; prp2 = (uint64_t)(uintptr_t)plist; }
        if (submit(false, OP_IO_READ, 1, (uint64_t)(uintptr_t)bounce, prp2, first, 0, blocks - 1)) return false;
        uint32_t got = blocks * per - skip; if (got > count) got = count;
        for (uint32_t i = 0; i < got * 512; i++) d[i] = bounce[skip * 512 + i];
        d += got * 512; lba += got; count -= got;
    }
    return true;
}
