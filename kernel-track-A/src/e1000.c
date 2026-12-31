#include "kernel.h"

/* Intel e1000 (82540EM family) Ethernet driver, polling, one TX + one RX ring. No interrupts, no DMA beyond our own rings.
 * Safety: all buffers come from the PMM (identity mapped, < 4 GiB); bus mastering is enabled only after rings are programmed;
 * every wait is bounded; e1000_shutdown() resets the NIC so it stops DMA. */
#define R32(o) (*(volatile uint32_t *)(uintptr_t)(base + (o)))
enum { CTRL = 0x00, STATUS = 0x08, ICR = 0x0C, IMC = 0xD8, RCTL = 0x100, TCTL = 0x400, TIPG = 0x410,
       RDBAL = 0x2800, RDBAH = 0x2804, RDLEN = 0x2808, RDH = 0x2810, RDT = 0x2818,
       TDBAL = 0x3800, TDBAH = 0x3804, TDLEN = 0x3808, TDH = 0x3810, TDT = 0x3818,
       RAL0 = 0x5400, RAH0 = 0x5404, MTA = 0x5200 };
#define NRX 16u
#define NTX 8u
#define BUFSZ 2048u
struct rxd { uint64_t addr; uint16_t len, csum; uint8_t status, errors; uint16_t special; } __attribute__((packed));
struct txd { uint64_t addr; uint16_t len; uint8_t cso, cmd, status, css; uint16_t special; } __attribute__((packed));

static uint64_t base;
static struct rxd *rx; static struct txd *tx;
static uint8_t *rxbuf, *txbuf;
static uint32_t rx_cur, tx_cur;
static uint8_t mac[6];
static bool ready;

static void mb(void) { __asm__ volatile("mfence" ::: "memory"); }

bool e1000_init(void) {
    uint8_t b, s, f;
    if (!pci_find(0x8086, 0x100E, &b, &s, &f) && !pci_find(0x8086, 0x100F, &b, &s, &f)) return false;
    uint32_t bar = pci_read32(b, s, f, 0x10);
    if (bar & 1) return false;
    uint64_t phys = bar & ~0xFull;
    if (((bar >> 1) & 3) == 2) phys |= (uint64_t)pci_read32(b, s, f, 0x14) << 32;
    if (!phys || !(base = paging_map_mmio(phys, 0x20000))) return false;
    R32(IMC) = 0xFFFFFFFFu;                                       /* no interrupts, we poll */
    R32(CTRL) |= 1u << 26;                                        /* RST */
    for (volatile uint32_t i = 0; i < 2000000 && (R32(CTRL) & (1u << 26)); i++) { }
    if (R32(CTRL) & (1u << 26)) return false;
    R32(IMC) = 0xFFFFFFFFu; (void)R32(ICR);
    R32(CTRL) |= (1u << 6);                                       /* SLU: set link up */
    uint32_t lo = R32(RAL0), hi = R32(RAH0);
    mac[0] = lo; mac[1] = lo >> 8; mac[2] = lo >> 16; mac[3] = lo >> 24; mac[4] = hi; mac[5] = hi >> 8;
    if (!(mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5])) return false;   /* no MAC programmed: do not guess */
    for (uint32_t i = 0; i < 128; i++) R32(MTA + i * 4) = 0;
    uint32_t rf = pmm_alloc_frame(), tf = pmm_alloc_frame();
    uint32_t rb = pmm_alloc_contiguous((NRX * BUFSZ) / 4096), tb = pmm_alloc_contiguous((NTX * BUFSZ) / 4096);
    if (!rf || !tf || !rb || !tb) return false;
    rx = (struct rxd *)(uintptr_t)rf; tx = (struct txd *)(uintptr_t)tf; rxbuf = (uint8_t *)(uintptr_t)rb; txbuf = (uint8_t *)(uintptr_t)tb;
    memset(rx, 0, 4096); memset(tx, 0, 4096); memset(rxbuf, 0, NRX * BUFSZ); memset(txbuf, 0, NTX * BUFSZ);
    for (uint32_t i = 0; i < NRX; i++) rx[i].addr = rb + i * BUFSZ;
    for (uint32_t i = 0; i < NTX; i++) { tx[i].addr = tb + i * BUFSZ; tx[i].status = 1; }   /* DD set = free */
    pci_write32(b, s, f, 4, (pci_read32(b, s, f, 4) & 0xFFFF) | 6);
    R32(RDBAL) = rf; R32(RDBAH) = 0; R32(RDLEN) = NRX * 16u; R32(RDH) = 0; R32(RDT) = NRX - 1; rx_cur = 0;
    R32(TDBAL) = tf; R32(TDBAH) = 0; R32(TDLEN) = NTX * 16u; R32(TDH) = 0; R32(TDT) = 0; tx_cur = 0;
    R32(TIPG) = 10 | (8 << 10) | (6 << 20);
    R32(TCTL) = (1u << 1) | (1u << 3) | (0x0Fu << 4) | (0x40u << 12);     /* EN, PSP, CT, COLD */
    R32(RCTL) = (1u << 1) | (1u << 15) | (1u << 26);                      /* EN, BAM (broadcast), SECRC; 2048 B buffers */
    ready = true;
    return true;
}

const uint8_t *e1000_mac(void) { return ready ? mac : 0; }
bool e1000_link_up(void) { return ready && (R32(STATUS) & 2u); }

uint32_t io_net_tx_bytes, io_net_rx_bytes;      /* Task Manager: frame bytes sent / received (wrap at 4 GiB) */
bool e1000_send(const void *frame, uint32_t len) {
    if (!ready || len < 14 || len > 1514) return false;
    struct txd *d = &tx[tx_cur];
    for (uint32_t i = 0; i < 2000000 && !(d->status & 1); i++) mb();       /* wait for slot (bounded) */
    if (!(d->status & 1)) return false;
    uint8_t *p = txbuf + tx_cur * BUFSZ;
    memcpy(p, frame, len);
    if (len < 60) { memset(p + len, 0, 60 - len); len = 60; }
    d->len = (uint16_t)len; d->cmd = 0x0B; d->status = 0;                  /* EOP | IFCS | RS */
    mb();
    tx_cur = (tx_cur + 1) % NTX;
    R32(TDT) = tx_cur;
    io_net_tx_bytes += len;
    return true;
}

/* returns frame length (0 = nothing waiting); frames longer than max are dropped */
uint32_t e1000_recv(void *buf, uint32_t max) {
    if (!ready) return 0;
    struct rxd *d = &rx[rx_cur];
    if (!(d->status & 1)) return 0;
    uint32_t n = d->len, ok = (d->status & 2) && !d->errors && n <= max;
    if (ok) memcpy(buf, rxbuf + rx_cur * BUFSZ, n); else n = 0;
    d->status = 0; mb();
    R32(RDT) = rx_cur;
    rx_cur = (rx_cur + 1) % NRX;
    io_net_rx_bytes += n;
    return n;
}

void e1000_shutdown(void) { if (ready) { R32(RCTL) = 0; R32(TCTL) = 0; R32(CTRL) |= 1u << 26; ready = false; } }

/* Real-peer test: ARP who-has 10.0.2.2 (QEMU user-net gateway) must be answered. */
bool e1000_selftest(void) {
    if (!e1000_init()) { kprintf("[e1000] no device\n"); return false; }
    const uint8_t *m = e1000_mac();
    kprintf("[e1000] mac %x:%x:%x:%x:%x:%x link=%d\n", m[0], m[1], m[2], m[3], m[4], m[5], e1000_link_up());
    uint8_t f[42] = { 0xff,0xff,0xff,0xff,0xff,0xff, 0,0,0,0,0,0, 0x08,0x06, 0,1, 8,0, 6,4, 0,1, 0,0,0,0,0,0, 10,0,2,15, 0,0,0,0,0,0, 10,0,2,2 };
    memcpy(f + 6, m, 6); memcpy(f + 22, m, 6);
    if (!e1000_send(f, 42)) { kprintf("[e1000] tx failed\n"); return false; }
    static uint8_t r[1536];
    for (uint64_t i = 0; i < 200000000ull; i++) {
        uint32_t n = e1000_recv(r, sizeof r);
        if (n >= 42 && r[12] == 0x08 && r[13] == 0x06 && r[21] == 2 && r[28] == 10 && r[29] == 0 && r[30] == 2 && r[31] == 2) {
            kprintf("[e1000] arp reply from 10.0.2.2 mac %x:%x:%x:%x:%x:%x\n", r[22], r[23], r[24], r[25], r[26], r[27]);
            e1000_shutdown();
            return true;
        }
    }
    kprintf("[e1000] no arp reply\n");
    return false;
}
