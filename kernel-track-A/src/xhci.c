#include "kernel.h"
#include "port.h"
#include "usb_bot.h"

/* xHCI (USB 3) host driver: polling, root-hub ports only (no external hubs), HID boot-protocol KEYBOARD/MOUSE and
 * read-only USB Mass Storage (Bulk-Only Transport + SCSI INQUIRY/READ CAPACITY/READ(10)).
 * No writes to any disk: no SCSI WRITE command exists. Physical == virtual (< 4 GiB); DMA memory from pmm frames. */
#define MAXDEV 4
#define RING 64u

typedef struct { uint32_t *trb; uint32_t enq; uint8_t cycle; } ring_t;
typedef struct {
    bool used; uint8_t slot, kind, dci, speed, port; uint8_t *devctx; ring_t ep0, hid, bin, bout; uint8_t *buf; uint8_t len;
    uint8_t dci_in, dci_out;
    uint8_t prev[8]; uint8_t held; uint32_t held_since, last_rep; bool dead;
} dev_t_;

static usb_msc_t g_msc;
static dev_t_   *g_msc_dev;
static uint8_t  *g_msc_dma;

static uint64_t base, opb, rtb, dbb;
static uint32_t cs, ctxbytes;                       /* context size: 32 or 64 bytes */
static uint32_t maxslots, maxports;
static ring_t cmd; static uint32_t *evt; static uint32_t evt_deq; static uint8_t evt_cycle = 1;
static uint64_t *dcbaa;
static dev_t_ dev[MAXDEV];
static bool ready;

#define R32(a) (*(volatile uint32_t *)(uintptr_t)(a))
static void wr64(uint64_t a, uint64_t v) { R32(a) = (uint32_t)v; R32(a + 4) = (uint32_t)(v >> 32); }
static void udelay(uint32_t us) { for (uint32_t i = 0; i < us; i++) io_wait(); }
static void mb(void) { __asm__ volatile("mfence" ::: "memory"); }
static void zero(void *p, uint32_t n) { uint8_t *b = p; for (uint32_t i = 0; i < n; i++) b[i] = 0; }
static void *dma_page(void) { uint32_t f = pmm_alloc_frame(); if (!f) return 0; zero((void *)(uintptr_t)f, 4096); return (void *)(uintptr_t)f; }

static bool wait_bits(uint64_t reg, uint32_t mask, uint32_t want, uint32_t ms) {
    for (uint32_t i = 0; i < ms * 10; i++) { if ((R32(reg) & mask) == want) return true; udelay(100); }
    return false;
}

static void ring_init(ring_t *r, void *page) { r->trb = page; r->enq = 0; r->cycle = 1; }
static void ring_push(ring_t *r, uint32_t p0, uint32_t p1, uint32_t p2, uint32_t ctrl) {
    uint32_t *t = r->trb + r->enq * 4;
    t[0] = p0; t[1] = p1; t[2] = p2; mb();
    t[3] = ctrl | r->cycle;
    if (++r->enq == RING - 1) {                                        /* last slot is a LINK TRB back to the start, toggle cycle */
        uint32_t *l = r->trb + r->enq * 4;
        l[0] = (uint32_t)(uintptr_t)r->trb; l[1] = 0; l[2] = 0; mb();
        l[3] = (6u << 10) | (1u << 1) | r->cycle;
        r->cycle ^= 1; r->enq = 0;
    }
}

typedef struct { uint32_t p0, p1, st, ctl; } ev_t;
static void handle_transfer(ev_t *e);

/* consume one event if present */
static bool ev_pop(ev_t *e) {
    volatile uint32_t *t = evt + evt_deq * 4;
    if ((t[3] & 1) != evt_cycle) return false;
    e->p0 = t[0]; e->p1 = t[1]; e->st = t[2]; e->ctl = t[3];
    if (++evt_deq == 256) { evt_deq = 0; evt_cycle ^= 1; }
    wr64(rtb + 0x20 + 0x18, ((uint64_t)(uintptr_t)(evt + evt_deq * 4)) | (1u << 3));     /* ERDP, clear EHB */
    return true;
}

/* wait for a command completion (type 33) or a transfer event (type 32) for `slot` during setup; returns completion code or -1 */
static int wait_done(uint32_t type, uint32_t *slot_out) {
    for (uint32_t i = 0; i < 3000000; i++) {                           /* ~ 1-3 s worst case */
        ev_t e;
        if (ev_pop(&e)) {
            uint32_t ty = (e.ctl >> 10) & 63;
            if (ty == type) { if (slot_out) *slot_out = e.ctl >> 24; return (int)(e.st >> 24); }
            if (ty == 32) handle_transfer(&e);                         /* HID data arriving while we enumerate another device */
            continue;
        }
        udelay(1);
    }
    return -1;
}

static int command(uint32_t p0, uint32_t p1, uint32_t ctrl, uint32_t *slot_out) {
    ring_push(&cmd, p0, p1, 0, ctrl);
    R32(dbb) = 0;
    return wait_done(33, slot_out);
}

/* ---- control transfer on EP0 ---- */
static int control(dev_t_ *d, uint8_t rt, uint8_t req, uint16_t val, uint16_t idx, uint16_t len, void *buf) {
    bool in = rt & 0x80;
    uint32_t trt = len ? (in ? 3u : 2u) : 0;
    ring_push(&d->ep0, (uint32_t)rt | ((uint32_t)req << 8) | ((uint32_t)val << 16), (uint32_t)idx | ((uint32_t)len << 16), 8, (2u << 10) | (1u << 6) | (trt << 16));
    if (len) ring_push(&d->ep0, (uint32_t)(uintptr_t)buf, 0, len, (3u << 10) | (in ? (1u << 16) : 0));
    ring_push(&d->ep0, 0, 0, 0, (4u << 10) | (1u << 5) | ((len && in) ? 0 : (1u << 16)));
    R32(dbb + 4u * d->slot) = 1;
    int c = wait_done(32, 0);
    return (c == 1 || c == 13) ? 0 : -1;
}

static uint32_t ep0_mps(uint8_t speed) { return speed == 2 ? 8 : speed == 4 ? 512 : 64; }

static bool setup_device(uint32_t port, uint8_t speed, dev_t_ *d) {
    uint32_t slot = 0;
    if (command(0, 0, 9u << 10, &slot) != 1 || !slot || slot > maxslots) return false;
    d->slot = (uint8_t)slot; d->speed = speed; d->port = (uint8_t)port;
    uint8_t *in = dma_page(); d->devctx = dma_page(); void *ep0r = dma_page();
    if (!in || !d->devctx || !ep0r) return false;
    ring_init(&d->ep0, ep0r);
    uint32_t *c = (uint32_t *)in;
    c[1] = 3;                                                             /* add flags: slot + EP0 */
    uint32_t *sl = (uint32_t *)(in + cs);
    sl[0] = ((uint32_t)speed << 20) | (1u << 27);                         /* 1 context entry (EP0) */
    sl[1] = port << 16;                                                   /* root hub port number */
    uint32_t *e0 = (uint32_t *)(in + 2 * cs);
    e0[1] = (3u << 1) | (4u << 3) | (ep0_mps(speed) << 16);              /* CErr 3, control, max packet */
    e0[2] = (uint32_t)(uintptr_t)ep0r | 1u; e0[3] = 0;                    /* TR dequeue pointer + DCS */
    e0[4] = 8;
    dcbaa[slot] = (uint64_t)(uintptr_t)d->devctx;
    if (command((uint32_t)(uintptr_t)in, 0, (11u << 10) | (slot << 24), 0) != 1) return false;   /* ADDRESS DEVICE */
    udelay(10000);
    return true;
}

static uint32_t ilog2(uint32_t v) { uint32_t r = 0; while (v >>= 1) r++; return r; }

static void on_hid(dev_t_ *d, const uint8_t *r);
static void queue_in(dev_t_ *d) {
    ring_push(&d->hid, (uint32_t)(uintptr_t)d->buf, 0, d->len, (1u << 10) | (1u << 5));
    R32(dbb + 4u * d->slot) = d->dci;
}

/* wait for a transfer event (type 32) matching (slot, dci); returns completion code or -1 */
static int wait_xfer(uint8_t slot, uint8_t dci, uint32_t *rem_out) {
    for (uint32_t i = 0; i < 3000000; i++) {
        ev_t e;
        if (ev_pop(&e)) {
            uint32_t ty = (e.ctl >> 10) & 63;
            if (ty == 32) {
                uint32_t es = e.ctl >> 24, ed = (e.ctl >> 16) & 31;
                if (es == slot && ed == dci) {
                    if (rem_out) *rem_out = e.st & 0xFFFFFFu;
                    return (int)(e.st >> 24);
                }
                handle_transfer(&e);
            }
            continue;
        }
        udelay(1);
    }
    return -1;
}

static bool xhci_bulk_xfer(void *ctx, bool dir_in, void *buf, uint32_t len, uint32_t *actual) {
    dev_t_ *d = (dev_t_ *)ctx;
    if (!d || !g_msc_dma || (len && !buf)) return false;
    uint8_t *p = (uint8_t *)buf;
    uint32_t done = 0;
    while (done < len) {
        uint32_t chunk = len - done;
        if (chunk > 4096u) chunk = 4096u;
        if (!dir_in) memcpy(g_msc_dma, p + done, chunk);
        ring_t *r = dir_in ? &d->bin : &d->bout;
        uint8_t dci = dir_in ? d->dci_in : d->dci_out;
        ring_push(r, (uint32_t)(uintptr_t)g_msc_dma, 0, chunk, (1u << 10) | (1u << 5));
        R32(dbb + 4u * d->slot) = dci;
        uint32_t rem = 0;
        int c = wait_xfer(d->slot, dci, &rem);
        if (c != 1 && c != 13) return false;
        uint32_t got = (rem <= chunk) ? (chunk - rem) : 0;
        if (dir_in && got) memcpy(p + done, g_msc_dma, got);
        done += got;
        if (got < chunk) break;
    }
    if (actual) *actual = done;
    return true;
}

static bool probe_msc(uint32_t port, uint8_t speed, dev_t_ *d, uint8_t cfgval, uint8_t iface,
                      uint8_t ep_in, uint16_t mps_in, uint8_t ep_out, uint16_t mps_out) {
    if (g_msc_dev || !ep_in || !ep_out) return false;
    if (control(d, 0x00, 9, cfgval, 0, 0, 0)) return false;
    (void)control(d, 0x21, 0xFF, 0, iface, 0, 0); /* Bulk-Only Mass Storage Reset (optional) */
    udelay(10000);

    d->kind = 3;
    d->dci_in  = (uint8_t)(ep_in * 2 + 1);
    d->dci_out = (uint8_t)(ep_out * 2);
    uint8_t max_dci = (d->dci_in > d->dci_out) ? d->dci_in : d->dci_out;

    void *ri = dma_page(), *ro = dma_page();
    uint8_t *in = dma_page();
    if (!g_msc_dma) g_msc_dma = dma_page();
    if (!ri || !ro || !in || !g_msc_dma) return false;
    ring_init(&d->bin, ri);
    ring_init(&d->bout, ro);

    uint32_t *ic = (uint32_t *)in;
    ic[1] = 1u | (1u << d->dci_in) | (1u << d->dci_out);
    uint32_t *sl = (uint32_t *)(in + cs);
    const uint32_t *os = (const uint32_t *)d->devctx;
    for (uint32_t i = 0; i < 8; i++) sl[i] = os[i];
    sl[0] = (sl[0] & 0x07FFFFFFu) | ((uint32_t)max_dci << 27);

    uint32_t *ei = (uint32_t *)(in + (d->dci_in + 1) * cs);
    ei[1] = (3u << 1) | (6u << 3) | ((uint32_t)mps_in << 16);  /* Bulk IN (EP_TYPE=6) */
    ei[2] = (uint32_t)(uintptr_t)ri | 1u; ei[3] = 0;
    ei[4] = (uint32_t)mps_in;

    uint32_t *eo = (uint32_t *)(in + (d->dci_out + 1) * cs);
    eo[1] = (3u << 1) | (2u << 3) | ((uint32_t)mps_out << 16); /* Bulk OUT (EP_TYPE=2) */
    eo[2] = (uint32_t)(uintptr_t)ro | 1u; eo[3] = 0;
    eo[4] = (uint32_t)mps_out;

    if (command((uint32_t)(uintptr_t)in, 0, (12u << 10) | ((uint32_t)d->slot << 24), 0) != 1) {
        kprintf("[xhci] port %u: MSC configure endpoint failed\n", port);
        return false;
    }
    if (!usb_bot_probe(&g_msc, xhci_bulk_xfer, d)) {
        kprintf("[xhci] port %u: MSC BOT/SCSI probe failed\n", port);
        return false;
    }
    d->used = true;
    g_msc_dev = d;
    kprintf("[xhci] port %u: USB MSC ready (%u blocks x %u B, speed %u)\n",
            port, g_msc.block_count, g_msc.block_size, speed);
    return true;
}

static bool probe_device(uint32_t port, uint8_t speed, dev_t_ *d) {
    if (!setup_device(port, speed, d)) { kprintf("[xhci] port %u: address device failed\n", port); return false; }
    uint8_t *b = dma_page(); if (!b) return false;
    if (control(d, 0x80, 6, 0x0100, 0, 8, b)) { kprintf("[xhci] port %u: device descriptor failed\n", port); return false; }
    if (control(d, 0x80, 6, 0x0200, 0, 9, b)) return false;
    uint32_t total = b[2] | ((uint32_t)b[3] << 8); if (total > 512) total = 512; if (total < 9) return false;
    if (control(d, 0x80, 6, 0x0200, 0, (uint16_t)total, b)) return false;
    uint8_t cfgval = b[5];
    int hid_iface = -1, kind = 0, hid_ep = 0, hid_mps = 0, hid_bi = 0;
    int msc_iface = -1; uint8_t msc_in = 0, msc_out = 0; uint16_t msc_in_mps = 0, msc_out_mps = 0;
    int cur_type = 0; /* 1=HID, 2=MSC */
    for (uint32_t o = 0; o + 2 <= total && b[o]; o += b[o]) {
        if (b[o + 1] == 4 && o + 9 <= total) {
            cur_type = 0;
            if (b[o + 5] == 3 && b[o + 6] == 1 && (b[o + 7] == 1 || b[o + 7] == 2) && hid_iface < 0) {
                hid_iface = b[o + 2]; kind = b[o + 7]; cur_type = 1;
            } else if (b[o + 5] == 8 && b[o + 6] == 6 && b[o + 7] == 0x50 && msc_iface < 0) {
                msc_iface = b[o + 2]; cur_type = 2;
            }
        } else if (b[o + 1] == 5 && o + 7 <= total) {
            uint8_t addr = b[o + 2], attr = b[o + 3] & 3;
            uint16_t mps = (uint16_t)(b[o + 4] | (b[o + 5] << 8));
            if (cur_type == 1 && !hid_ep && (addr & 0x80) && attr == 3) {
                hid_ep = addr & 0xF; hid_mps = mps; hid_bi = b[o + 6];
                d->kind = (uint8_t)kind; d->dci = (uint8_t)(hid_ep * 2 + 1);
            } else if (cur_type == 2 && attr == 2) {
                if ((addr & 0x80) && !msc_in) { msc_in = addr & 0xF; msc_in_mps = mps ? mps : 512; }
                else if (!(addr & 0x80) && !msc_out) { msc_out = addr & 0xF; msc_out_mps = mps ? mps : 512; }
            }
        }
    }
    if (msc_iface >= 0 && msc_in && msc_out) {
        return probe_msc(port, speed, d, cfgval, (uint8_t)msc_iface, msc_in, msc_in_mps, msc_out, msc_out_mps);
    }
    if (!hid_ep) return false;
    int iface = hid_iface, mps = hid_mps, bi = hid_bi;
    if (control(d, 0x00, 9, cfgval, 0, 0, 0)) return false;                /* SET_CONFIGURATION */
    control(d, 0x21, 0x0B, 0, (uint16_t)iface, 0, 0);                      /* SET_PROTOCOL boot (ignore failure: many devices are boot-only) */
    control(d, 0x21, 0x0A, 0, (uint16_t)iface, 0, 0);                      /* SET_IDLE 0 */
    d->len = (uint8_t)(mps > 8 ? 8 : mps); if (d->len < 3) d->len = 8;
    d->buf = dma_page(); void *hr = dma_page(); uint8_t *in = dma_page();
    if (!d->buf || !hr || !in) return false;
    ring_init(&d->hid, hr);
    uint32_t *ic = (uint32_t *)in; ic[1] = 1u | (1u << d->dci);
    uint32_t *sl = (uint32_t *)(in + cs); const uint32_t *os = (const uint32_t *)d->devctx;
    for (uint32_t i = 0; i < 8; i++) sl[i] = os[i];                        /* start from the controller's current slot context */
    sl[0] = (sl[0] & 0x07FFFFFFu) | ((uint32_t)d->dci << 27);
    uint32_t *ep = (uint32_t *)(in + (d->dci + 1) * cs);
    uint32_t iv = (speed == 1 || speed == 2) ? ilog2((uint32_t)bi * 8) : (uint32_t)(bi ? bi - 1 : 0);
    if (speed == 1 || speed == 2) { if (iv < 3) iv = 3; if (iv > 10) iv = 10; } else if (iv > 15) iv = 15;
    ep[0] = iv << 16;
    ep[1] = (3u << 1) | (7u << 3) | ((uint32_t)mps << 16);                 /* CErr 3, interrupt IN, max packet */
    ep[2] = (uint32_t)(uintptr_t)hr | 1u; ep[3] = 0;
    ep[4] = (uint32_t)mps | ((uint32_t)mps << 16);
    if (command((uint32_t)(uintptr_t)in, 0, (12u << 10) | ((uint32_t)d->slot << 24), 0) != 1) { kprintf("[xhci] port %u: configure endpoint failed\n", port); return false; }
    d->used = true;
    queue_in(d);
    kprintf("[xhci] port %u: USB %s (speed %u) ready\n", port, d->kind == 1 ? "keyboard" : "mouse", speed);
    return true;
}

/* ---- HID reports ---- */
static const uint8_t hid2set1[0x39] = {   /* usage 0x04.. -> PS/2 set-1 scancode; index = usage */
    [0x04]=0x1E,[0x05]=0x30,[0x06]=0x2E,[0x07]=0x20,[0x08]=0x12,[0x09]=0x21,[0x0A]=0x22,[0x0B]=0x23,[0x0C]=0x17,[0x0D]=0x24,[0x0E]=0x25,[0x0F]=0x26,
    [0x10]=0x32,[0x11]=0x31,[0x12]=0x18,[0x13]=0x19,[0x14]=0x10,[0x15]=0x13,[0x16]=0x1F,[0x17]=0x14,[0x18]=0x16,[0x19]=0x2F,[0x1A]=0x11,[0x1B]=0x2D,[0x1C]=0x15,[0x1D]=0x2C,
    [0x1E]=0x02,[0x1F]=0x03,[0x20]=0x04,[0x21]=0x05,[0x22]=0x06,[0x23]=0x07,[0x24]=0x08,[0x25]=0x09,[0x26]=0x0A,[0x27]=0x0B,
    [0x28]=0x1C,[0x29]=0x01,[0x2A]=0x0E,[0x2B]=0x0F,[0x2C]=0x39,[0x2D]=0x0C,[0x2E]=0x0D,[0x2F]=0x1A,[0x30]=0x1B,[0x31]=0x2B,[0x32]=0x2B,[0x33]=0x27,[0x34]=0x28,[0x35]=0x29,[0x36]=0x33,[0x37]=0x34,[0x38]=0x35,
};
/* key -> scancode (low byte) with bit 8 = needs E0 prefix; 0 = unsupported */
static uint16_t key_sc(uint8_t u) {
    if (u == 0x39) return 0x3A;                                           /* Caps Lock */
    if (u == 0x4F) return 0x100 | 0x4D;
    if (u == 0x50) return 0x100 | 0x4B;
    if (u == 0x51) return 0x100 | 0x50;
    if (u == 0x52) return 0x100 | 0x48;
    return u < sizeof hid2set1 ? hid2set1[u] : 0;
}
static void emit(uint16_t sc, bool release) {
    if (sc & 0x100) keyboard_feed(0xE0);
    keyboard_feed((uint8_t)(sc & 0x7F) | (release ? 0x80 : 0));
}
static void on_hid(dev_t_ *d, const uint8_t *r) {
    if (d->kind == 2) { mouse_inject((int8_t)r[1], (int8_t)r[2], r[0] & 7); return; }
    if (r[2] == 1) return;                                                 /* error roll-over */
    static const uint16_t modsc[8] = { 0x1D, 0x2A, 0x38, 0x15B, 0x11D, 0x36, 0x138, 0x15C };
    uint8_t dm = r[0] ^ d->prev[0];
    for (int i = 0; i < 8; i++) if (dm & (1 << i)) emit(modsc[i], !(r[0] & (1 << i)));
    for (int i = 2; i < 8; i++) {                                         /* released keys */
        uint8_t u = d->prev[i]; if (!u) continue;
        bool still = false; for (int j = 2; j < 8; j++) if (r[j] == u) still = true;
        if (!still) { uint16_t sc = key_sc(u); if (sc) emit(sc, true); if (d->held == u) d->held = 0; }
    }
    for (int i = 2; i < 8; i++) {                                         /* new keys */
        uint8_t u = r[i]; if (!u) continue;
        bool had = false; for (int j = 2; j < 8; j++) if (d->prev[j] == u) had = true;
        if (!had) { uint16_t sc = key_sc(u); if (sc) { emit(sc, false); d->held = u; d->held_since = d->last_rep = timer_ticks(); } }
    }
    for (int i = 0; i < 8; i++) d->prev[i] = r[i];
}

static void handle_transfer(ev_t *e) {
    uint32_t slot = e->ctl >> 24, dci = (e->ctl >> 16) & 31, code = e->st >> 24;
    for (int i = 0; i < MAXDEV; i++) {
        dev_t_ *d = &dev[i];
        if (!d->used || d->slot != slot || d->dci != dci) continue;
        if (code == 1 || code == 13) { uint8_t r[8]; for (int k = 0; k < 8; k++) r[k] = k < d->len ? d->buf[k] : 0; on_hid(d, r); queue_in(d); }
        else if (!d->dead) { d->dead = true; kprintf("[xhci] slot %u: transfer error %u, device stopped\n", slot, code); }
        return;
    }
}

/* called from the 100 Hz tick (IRQ context) */
void usb_poll(void) {
    if (!ready) return;
    ev_t e; int guard = 0;
    while (guard++ < 32 && ev_pop(&e)) if (((e.ctl >> 10) & 63) == 32) handle_transfer(&e);
    uint32_t now = timer_ticks();
    for (int i = 0; i < MAXDEV; i++) {                                    /* software key repeat: 500 ms delay, then ~30/s */
        dev_t_ *d = &dev[i];
        if (!d->used || d->kind != 1 || !d->held) continue;
        if (now - d->held_since >= 50 && now - d->last_rep >= 3) { uint16_t sc = key_sc(d->held); if (sc) emit(sc, false); d->last_rep = now; }
    }
}

bool usb_init(void) {
    uint8_t b, s, f;
    if (!pci_find_class(0x0C, 0x03, 0x30, &b, &s, &f)) return false;
    uint32_t bar = pci_read32(b, s, f, 0x10);
    if (bar & 1) return false;
    uint64_t phys = bar & ~0xFull;
    if (((bar >> 1) & 3) == 2) phys |= (uint64_t)pci_read32(b, s, f, 0x14) << 32;
    if (!phys || !(base = paging_map_mmio(phys, 0x10000))) { kprintf("[xhci] BAR at 0x%x%08x cannot be mapped, skipped\n", (uint32_t)(phys >> 32), (uint32_t)phys); return false; }
    pci_write32(b, s, f, 4, (pci_read32(b, s, f, 4) & 0xFFFF) | 6);
    uint32_t caplen = R32(base) & 0xFF, hcs1 = R32(base + 4), hcs2 = R32(base + 8), hcc = R32(base + 0x10);
    opb = base + caplen; dbb = base + (R32(base + 0x14) & ~3u); rtb = base + (R32(base + 0x18) & ~0x1Fu);
    maxslots = hcs1 & 0xFF; maxports = hcs1 >> 24; cs = (hcc & 4) ? 64 : 32; ctxbytes = cs * 32;
    if (maxslots > 64) maxslots = 64;
    /* take the controller from the firmware (USB legacy support capability) so SMM stops touching it */
    for (uint32_t off = (hcc >> 16) << 2, n = 0; off && n < 64; n++) {
        uint32_t v = R32(base + off);
        if ((v & 0xFF) == 1) {
            R32(base + off) = v | (1u << 24);
            for (int i = 0; i < 1000 && (R32(base + off) & (1u << 16)); i++) udelay(1000);
            uint32_t c = R32(base + off + 4); R32(base + off + 4) = (c & ((3u << 1) + (0xFFu << 5) + (7u << 17))) | (7u << 29);
        }
        uint32_t nx = (v >> 8) & 0xFF; if (!nx) break; off += nx << 2;
    }
    R32(opb) &= ~1u;                                                      /* stop, then reset */
    if (!wait_bits(opb + 4, 1, 1, 200)) { kprintf("[xhci] controller did not halt\n"); return false; }
    R32(opb) |= 2u;
    if (!wait_bits(opb, 2, 0, 1000) || !wait_bits(opb + 4, 1u << 11, 0, 1000)) { kprintf("[xhci] reset timed out\n"); return false; }
    dcbaa = dma_page(); void *cr = dma_page(); evt = dma_page(); uint32_t *erst = dma_page();
    if (!dcbaa || !cr || !evt || !erst) return false;
    uint32_t spb = (((hcs2 >> 21) & 0x1F) << 5) | ((hcs2 >> 27) & 0x1F);
    if (spb) {
        uint64_t *arr = dma_page(); if (!arr || spb > 500) return false;
        for (uint32_t i = 0; i < spb; i++) { void *p = dma_page(); if (!p) return false; arr[i] = (uint64_t)(uintptr_t)p; }
        dcbaa[0] = (uint64_t)(uintptr_t)arr;
    }
    ring_init(&cmd, cr);
    R32(opb + 0x38) = maxslots;                                           /* CONFIG */
    wr64(opb + 0x30, (uint64_t)(uintptr_t)dcbaa);
    wr64(opb + 0x18, (uint64_t)(uintptr_t)cr | 1u);                       /* CRCR with RCS */
    erst[0] = (uint32_t)(uintptr_t)evt; erst[1] = 0; erst[2] = 256; erst[3] = 0;
    R32(rtb + 0x20 + 0x08) = 1;                                           /* ERSTSZ */
    wr64(rtb + 0x20 + 0x18, (uint64_t)(uintptr_t)evt);                    /* ERDP */
    wr64(rtb + 0x20 + 0x10, (uint64_t)(uintptr_t)erst);                   /* ERSTBA (last: arms the ring) */
    R32(opb) |= 1u;                                                       /* run, interrupts stay off: we poll */
    if (!wait_bits(opb + 4, 1, 0, 200)) { kprintf("[xhci] controller did not start\n"); return false; }
    udelay(100000);                                                       /* ports need time to detect devices */
    int found = 0;
    for (uint32_t p = 1; p <= maxports && p <= 32; p++) {
        uint64_t ps = opb + 0x400 + 0x10ull * (p - 1);
        uint32_t v = R32(ps);
        if (!(v & 1)) continue;                                           /* nothing connected */
        R32(ps) = (v & 0x0E01C3E0u) | 0x00FE0000u;                        /* clear change bits, keep power/other bits */
        if (!(R32(ps) & 2)) {                                             /* not enabled yet: reset the port (USB 2 devices; USB 3 trains by itself) */
            R32(ps) = (R32(ps) & 0x0E01C3E0u) | (1u << 4);
            wait_bits(ps, 1u << 21, 1u << 21, 500);
            R32(ps) = (R32(ps) & 0x0E01C3E0u) | 0x00FE0000u;
            udelay(20000);
        }
        v = R32(ps);
        if (!(v & 2)) continue;
        uint8_t speed = (uint8_t)((v >> 10) & 0xF);
        for (int i = 0; i < MAXDEV; i++) if (!dev[i].used) { zero(&dev[i], sizeof dev[i]); if (probe_device(p, speed, &dev[i])) found++; break; }
    }
    ready = true;
    kprintf("[xhci] %u port(s), %d device(s)\n", maxports, found);
    return found > 0;
}

uint32_t usb_msc_sectors(void) {
    if (!g_msc.ready) return 0;
    uint64_t s512 = ((uint64_t)g_msc.block_count * g_msc.block_size) / 512u;
    return s512 > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)s512;
}

bool usb_msc_read(uint32_t lba512, uint32_t count512, void *buf) {
    if (!g_msc.ready || !count512 || !buf) return false;
    uint32_t spb = g_msc.block_size / 512u;
    if (!spb) return false;
    if (spb == 1) {
        uint8_t *p = (uint8_t *)buf;
        while (count512) {
            uint16_t chunk = (count512 > 8u) ? 8u : (uint16_t)count512;
            if (!usb_bot_read_blocks(&g_msc, lba512, chunk, p)) return false;
            lba512 += chunk; count512 -= chunk; p += (uint32_t)chunk * 512u;
        }
        return true;
    }
    /* Native block size > 512 (e.g. 4096 B): read aligned native blocks into scratch */
    static uint8_t blk_scratch[4096];
    uint8_t *p = (uint8_t *)buf;
    for (uint32_t i = 0; i < count512; i++) {
        uint32_t cur = lba512 + i;
        uint32_t nat_lba = cur / spb;
        uint32_t off = (cur % spb) * 512u;
        if (!usb_bot_read_blocks(&g_msc, nat_lba, 1, blk_scratch)) return false;
        memcpy(p + i * 512u, blk_scratch + off, 512u);
    }
    return true;
}
