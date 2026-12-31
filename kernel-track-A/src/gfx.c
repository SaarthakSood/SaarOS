#include "kernel.h"
#include "config.h"
#include "port.h"

#define VBE_IDX  0x01CE
#define VBE_DATA 0x01CF
static void     vbe_w(uint16_t i, uint16_t v) { outw(VBE_IDX, i); outw(VBE_DATA, v); }
static uint16_t vbe_r(uint16_t i) { outw(VBE_IDX, i); return inw(VBE_DATA); }

static volatile uint32_t *lfb;     /* real framebuffer (PCI BAR0) */
static uint32_t *back;             /* back buffer in RAM (identity-mapped physical frames) */
static uint32_t *cur;              /* current drawing target: the back buffer, or an app canvas */
static uint32_t cw, chh;           /* size of the current target */
static uint32_t W, H, back_frames;
static uint32_t *shadow;           /* what the real framebuffer currently holds (delta flip); NULL = always copy everything */
static bool shadow_ok;
static uint8_t font[256][16];
static uint64_t bfb_addr; static uint32_t bfb_pitch, bfb_w, bfb_h, bfb_bpp;   /* bootloader framebuffer (UEFI GOP): fixed mode, no Bochs VBE needed */
extern const uint8_t font8x16_data[];      /* 8x16 glyphs, copied from the VGA font RAM */
static bool font_ok;
static uint8_t text_g5, text_g6;   /* VGA text-mode graphics-controller regs, restored on gfx_close */

static uint8_t rd(uint16_t idx_port, uint8_t i) { outb(idx_port, i); return inb(idx_port + 1); }
static void    wr(uint16_t idx_port, uint8_t i, uint8_t v) { outb(idx_port, i); outb(idx_port + 1, v); }

/* The BIOS font lives in plane 2 of VGA memory while in text mode. Read it out before leaving text mode. */
#ifndef HOSTED
static void load_font(void) {
    uint8_t s2 = rd(0x3C4, 2), s4 = rd(0x3C4, 4), g4 = rd(0x3CE, 4), g5 = rd(0x3CE, 5), g6 = rd(0x3CE, 6);
    text_g5 = g5; text_g6 = g6;
    wr(0x3C4, 2, 0x04); wr(0x3C4, 4, 0x07);
    wr(0x3CE, 4, 0x02); wr(0x3CE, 5, 0x00); wr(0x3CE, 6, 0x00);
    volatile uint8_t *p = (volatile uint8_t *)0xA0000;
    for (int ch = 0; ch < 256; ch++)
        for (int r = 0; r < 16; r++) font[ch][r] = p[ch * 32 + r];
    wr(0x3C4, 2, s2); wr(0x3C4, 4, s4);
    wr(0x3CE, 4, g4); wr(0x3CE, 5, g5); wr(0x3CE, 6, g6);
    font_ok = true;
}
#endif

#ifdef HOSTED
/* Track B: hosted build. Screen = Linux framebuffer (or headless PPM) provided by hosted/host.c */
extern uint32_t *host_fb_map(uint32_t *w, uint32_t *h);
extern void host_present(void);
bool gfx_init(uint32_t w, uint32_t h) {
    uint32_t *p = host_fb_map(&w, &h);
    if (!p) return false;
    W = w; H = h; lfb = (volatile uint32_t *)p; cw = w; chh = h;
    back = (uint32_t *)kmalloc((size_t)w * h * 4); if (!back) return false;
    cur = back; memset(back, 0, (size_t)w * h * 4);
    font_ok = true;
    return true;
}
#else
bool gfx_set_boot_fb(uint64_t addr, uint32_t pitch, uint32_t w, uint32_t h, uint32_t bpp) {
    if ((bpp != 32 && bpp != 24) || !addr || addr > 0xFFFFFFFFull - (uint64_t)pitch * h || w < 640 || h < 480 || w > 4096 || h > 4096 || pitch < w * (bpp / 8)) return false;
    if (bpp == 32 && (pitch & 3)) return false;
    bfb_addr = addr; bfb_pitch = pitch; bfb_w = w; bfb_h = h; bfb_bpp = bpp; return true;
}
bool gfx_boot_fb_active(void) { return bfb_addr != 0; }
static uint32_t pitch_px;
bool gfx_init(uint32_t w, uint32_t h) {
    uint8_t bus, slot, fn;
    if (bfb_addr) {                                                /* UEFI/GOP: the mode is whatever the firmware gave us */
        if (back) return false;
        back_frames = (bfb_w * bfb_h * 4 + 4095) / 4096;
        uint32_t b = pmm_alloc_contiguous(back_frames); if (!b) return false;
        if (!font_ok) { for (int i = 0; i < 256 * 16; i++) ((uint8_t *)font)[i] = font8x16_data[i]; font_ok = true; }
        paging_mark_uncached(bfb_addr, (uint64_t)bfb_pitch * bfb_h);
        W = bfb_w; H = bfb_h; pitch_px = bfb_bpp == 32 ? bfb_pitch / 4 : 0; lfb = (volatile uint32_t *)(uintptr_t)bfb_addr; back = (uint32_t *)(uintptr_t)b; cur = back; cw = W; chh = H;
        memset(back, 0, W * H * 4);
        (void)w; (void)h; return true;
    }
    if (!pci_find(0x1234, 0x1111, &bus, &slot, &fn) && !pci_find(0x80EE, 0xBEEF, &bus, &slot, &fn)) return false;
    if (vbe_r(0) < 0xB0C0) return false;
    uint32_t bar0 = pci_read32(bus, slot, fn, 0x10) & ~0xFu;
    if (!bar0) return false;
    pci_write32(bus, slot, fn, 0x04, pci_read32(bus, slot, fn, 0x04) | 0x2);     /* enable memory space */

    if (w < 640 || h < 480 || w > 4096 || h > 4096) return false;
    uint32_t vram = (uint32_t)vbe_r(0x0A) << 16;                 /* video memory in 64 KiB units; 0 = adapter does not say */
    if (vram && w * h * 4 > vram) return false;
    back_frames = (w * h * 4 + 4095) / 4096;
    uint32_t b = pmm_alloc_contiguous(back_frames);
    if (!b) return false;
    if (!font_ok) load_font();                  /* must happen while still in text mode */

    vbe_w(4, 0); vbe_w(1, (uint16_t)w); vbe_w(2, (uint16_t)h); vbe_w(3, 32); vbe_w(4, 0x41);   /* enable + linear fb */
    if (vbe_r(1) != w || vbe_r(2) != h) {                        /* the adapter refused the mode: undo and let the caller try another */
        vbe_w(4, 0); wr(0x3CE, 5, text_g5); wr(0x3CE, 6, text_g6);
        for (uint32_t i = 0; i < back_frames; i++) pmm_free_frame(b + i * 4096);
        return false;
    }
    W = w; H = h; lfb = (volatile uint32_t *)(uintptr_t)bar0; back = (uint32_t *)(uintptr_t)b; cur = back; cw = w; chh = h;
    memset(back, 0, w * h * 4);
#if CONFIG_GFX_DELTA_FLIP
    { uint32_t sp = pmm_alloc_contiguous(back_frames); shadow = sp ? (uint32_t *)(uintptr_t)sp : NULL; shadow_ok = false; }
#endif
    return true;
}

/* switch the Bochs/QEMU/VirtualBox adapter to another mode while the desktop is running. false = nothing changed (the old mode keeps working):
 * the firmware GOP framebuffer cannot be re-programmed after boot, the adapter refused the size, or there is not enough memory */
bool gfx_mode_possible(uint32_t w, uint32_t h) {
    if (!back || bfb_addr || w < 640 || h < 480 || w > 4096 || h > 4096) return false;
    uint32_t vram = (uint32_t)vbe_r(0x0A) << 16;
    return !vram || w * h * 4 <= vram;
}
bool gfx_set_mode(uint32_t w, uint32_t h) {
    if (!gfx_mode_possible(w, h)) return false;
    if (w == W && h == H) return true;
    uint32_t nf = (w * h * 4 + 4095) / 4096, nb = pmm_alloc_contiguous(nf);
    if (!nb) return false;
    uint32_t ns = 0;
#if CONFIG_GFX_DELTA_FLIP
    ns = pmm_alloc_contiguous(nf);                               /* optional: without it flips copy everything */
#endif
    uint32_t ow = W, oh = H;
    vbe_w(4, 0); vbe_w(1, (uint16_t)w); vbe_w(2, (uint16_t)h); vbe_w(3, 32); vbe_w(4, 0x41);
    if (vbe_r(1) != w || vbe_r(2) != h) {                        /* refused: put the old mode back */
        vbe_w(4, 0); vbe_w(1, (uint16_t)ow); vbe_w(2, (uint16_t)oh); vbe_w(3, 32); vbe_w(4, 0x41);
        for (uint32_t i = 0; i < nf; i++) { pmm_free_frame(nb + i * 4096); if (ns) pmm_free_frame(ns + i * 4096); }
        return false;
    }
    for (uint32_t i = 0; i < back_frames; i++) pmm_free_frame((uint32_t)(uintptr_t)back + i * 4096);
    if (shadow) for (uint32_t i = 0; i < back_frames; i++) pmm_free_frame((uint32_t)(uintptr_t)shadow + i * 4096);
    back_frames = nf; W = w; H = h; cw = w; chh = h;
    back = (uint32_t *)(uintptr_t)nb; cur = back; shadow = ns ? (uint32_t *)(uintptr_t)ns : NULL; shadow_ok = false;
    memset(back, 0, w * h * 4);
    return true;
}

#endif

static uint32_t pref_w, pref_h;
void gfx_pref_mode(uint32_t w, uint32_t h) { pref_w = w; pref_h = h; }
bool gfx_init_best(void) {
    static const uint16_t modes[][2] = { { GFX_DEF_W, GFX_DEF_H }, { 1024, 768 }, { 800, 600 } };
    if (pref_w && gfx_init(pref_w, pref_h)) return true;
    for (unsigned i = 0; i < sizeof modes / sizeof modes[0]; i++) if (gfx_init(modes[i][0], modes[i][1])) return true;
    return false;
}

#ifdef HOSTED
bool gfx_mode_possible(uint32_t w, uint32_t h) { (void)w; (void)h; return false; }
bool gfx_set_mode(uint32_t w, uint32_t h) { (void)w; (void)h; return false; }
void gfx_close(void) { if (back) kfree(back); back = NULL; cur = NULL; lfb = NULL; }
#else
void gfx_close(void) {
    if (!back) return;
    if (!bfb_addr) {
    vbe_w(4, 0);                                /* leave VBE ... */
    wr(0x3CE, 5, text_g5); wr(0x3CE, 6, text_g6);   /* ... and restore text-mode VGA regs (enabling VBE sets GR6 to graphics) */
    }
    for (uint32_t i = 0; i < back_frames; i++) pmm_free_frame((uint32_t)(uintptr_t)back + i * 4096);
    if (shadow) for (uint32_t i = 0; i < back_frames; i++) pmm_free_frame((uint32_t)(uintptr_t)shadow + i * 4096);
    shadow = NULL; shadow_ok = false;
    back = NULL; cur = NULL; lfb = NULL;
    if (!bfb_addr) vga_clear();
}

#endif

uint32_t gfx_width(void)  { return W; }
uint32_t gfx_height(void) { return H; }

void gfx_back_save(int x, int y, int w, int h, uint32_t *buf) {
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) {
        int px = x + i, py = y + j;
        buf[j * w + i] = (back && px >= 0 && py >= 0 && (uint32_t)px < W && (uint32_t)py < H) ? back[(uint32_t)py * W + (uint32_t)px] : 0;
    }
}
void gfx_back_restore(int x, int y, int w, int h, const uint32_t *buf) {
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) {
        int px = x + i, py = y + j;
        if (back && px >= 0 && py >= 0 && (uint32_t)px < W && (uint32_t)py < H) back[(uint32_t)py * W + (uint32_t)px] = buf[j * w + i];
    }
}
void gfx_pixel(int x, int y, uint32_t c) { if (cur && x >= 0 && y >= 0 && (uint32_t)x < cw && (uint32_t)y < chh) cur[(uint32_t)y * cw + (uint32_t)x] = c; }
uint32_t gfx_hw_pixel(int x, int y) { return lfb ? lfb[(uint32_t)y * W + (uint32_t)x] : 0; }

void gfx_rect(int x, int y, int w, int h, uint32_t c) {
    if (!cur) return;
    int x1 = x + w, y1 = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > (int)cw) x1 = (int)cw;
    if (y1 > (int)chh) y1 = (int)chh;
    for (int j = y; j < y1; j++) {
        uint32_t *row = cur + (uint32_t)j * cw;
        for (int i = x; i < x1; i++) row[i] = c;
    }
}

void gfx_target(uint32_t *buf, uint32_t w, uint32_t h) {
    if (buf) { cur = buf; cw = w; chh = h; } else { cur = back; cw = W; chh = H; }
}

void gfx_char(int x, int y, char ch, uint32_t fg) {
    const uint8_t *g = font[(uint8_t)ch];
    for (int r = 0; r < 16; r++)
        for (int c = 0; c < 8; c++)
            if (g[r] & (0x80 >> c)) gfx_pixel(x + c, y + r, fg);
}
void gfx_text(int x, int y, const char *s, uint32_t fg) { for (; *s; s++, x += 8) gfx_char(x, y, *s, fg); }

static inline void copy64(void *d, const void *s, uint32_t qwords) {
    __asm__ volatile("cld; rep movsq" : "+D"(d), "+S"(s), "+c"(qwords) : : "memory");
}

void gfx_flip(void) {
    if (!back) return;
#ifdef HOSTED
    memcpy((void *)lfb, back, (size_t)W * H * 4); host_present(); return;
#endif
    uint64_t t0 = perf_tsc();
    uint32_t n = W * H;
#if CONFIG_GFX_DELTA_FLIP
    if (shadow && shadow_ok) {
        /* per row: find the first and last 8-byte word that differs from what the screen already shows, copy just that span */
        uint32_t nw = W >> 1;
        for (uint32_t y = 0; y < H; y++) {
            const uint64_t *s = (const uint64_t *)(back + y * W), *h = (const uint64_t *)(shadow + y * W);
            uint32_t i = 0;
            while (i + 4 <= nw && !((s[i] ^ h[i]) | (s[i + 1] ^ h[i + 1]) | (s[i + 2] ^ h[i + 2]) | (s[i + 3] ^ h[i + 3]))) i += 4;
            while (i < nw && s[i] == h[i]) i++;
            if (i < nw) {
                uint32_t j = nw - 1;
                while (j > i && s[j] == h[j]) j--;
                uint32_t cnt = j - i + 1;
                copy64((void *)((volatile uint64_t *)(lfb + y * W) + i), s + i, cnt);
                copy64((void *)((uint64_t *)(shadow + y * W) + i), s + i, cnt);
            }
            if ((W & 1) && back[y * W + W - 1] != shadow[y * W + W - 1]) {
                lfb[y * W + W - 1] = shadow[y * W + W - 1] = back[y * W + W - 1];
            }
        }
        perf_add(PERF_FLIP, perf_tsc() - t0);
        return;
    }
#endif
#ifndef HOSTED
    if (bfb_addr && bfb_bpp == 24) {                                  /* 3 bytes per pixel (GRUB gave a 24 bpp mode): pack each row, 0x00RRGGBB -> B,G,R */
        for (uint32_t y = 0; y < H; y++) {
            volatile uint8_t *d = (volatile uint8_t *)lfb + (size_t)y * bfb_pitch; const uint32_t *s = back + (size_t)y * W;
            for (uint32_t x = 0; x < W; x++) { uint32_t p = s[x]; d[0] = (uint8_t)p; d[1] = (uint8_t)(p >> 8); d[2] = (uint8_t)(p >> 16); d += 3; }
        }
        perf_add(PERF_FLIP, perf_tsc() - t0); return;
    }
    if (pitch_px && pitch_px != W) {                                  /* firmware pitch differs from width: copy row by row, no delta tracking */
        for (uint32_t y = 0; y < H; y++) copy64((void *)(lfb + (size_t)y * pitch_px), back + (size_t)y * W, W >> 1);
        perf_add(PERF_FLIP, perf_tsc() - t0); return;
    }
#endif
    uint32_t *d = (uint32_t *)lfb, *s = back;
#if CONFIG_GFX_FAST_BLIT
    uint32_t q = n >> 1;
    __asm__ volatile("cld; rep movsq" : "+D"(d), "+S"(s), "+c"(q) : : "memory");
    if (n & 1) *d = *s;
#else
    __asm__ volatile("cld; rep movsl" : "+D"(d), "+S"(s), "+c"(n) : : "memory");
#endif
#if CONFIG_GFX_DELTA_FLIP
    if (shadow) { memcpy(shadow, back, W * H * 4); shadow_ok = true; }
#endif
    perf_add(PERF_FLIP, perf_tsc() - t0);
}

void gfx_flip_dirty(const dirty_t *d) {
    if (!back || !d || dirty_empty(d)) return;
    int n = dirty_count(d);
#ifdef HOSTED
    for (int i = 0; i < n; i++) {
        drect_t r = dirty_get(d, i);
        for (int y = r.y; y < r.y + r.h; y++) {
            memcpy((uint32_t *)lfb + (size_t)y * W + r.x,
                   back + (size_t)y * W + r.x,
                   (size_t)r.w * 4);
        }
    }
    host_present();
    return;
#else
    uint64_t t0 = perf_tsc();
    if (bfb_addr && bfb_bpp == 24) {
        for (int i = 0; i < n; i++) {
            drect_t r = dirty_get(d, i);
            for (int y = r.y; y < r.y + r.h; y++) {
                volatile uint8_t *dst = (volatile uint8_t *)lfb + (size_t)y * bfb_pitch + (size_t)r.x * 3;
                const uint32_t *src = back + (size_t)y * W + r.x;
                for (int x = 0; x < r.w; x++) {
                    uint32_t p = src[x];
                    dst[0] = (uint8_t)p; dst[1] = (uint8_t)(p >> 8); dst[2] = (uint8_t)(p >> 16);
                    dst += 3;
                }
            }
        }
        perf_add(PERF_FLIP, perf_tsc() - t0);
        return;
    }
    uint32_t dst_stride = (pitch_px && pitch_px != W) ? pitch_px : W;
    for (int i = 0; i < n; i++) {
        drect_t r = dirty_get(d, i);
        for (int y = r.y; y < r.y + r.h; y++) {
            const uint32_t *src = back + (size_t)y * W + r.x;
            volatile uint32_t *dst = lfb + (size_t)y * dst_stride + r.x;
#if CONFIG_GFX_DELTA_FLIP
            if (shadow && shadow_ok && dst_stride == W) {
                uint32_t *sh = shadow + (size_t)y * W + r.x;
                int x = 0;
                while (x < r.w) {
                    while (x < r.w && src[x] == sh[x]) x++;
                    if (x >= r.w) break;
                    int s0 = x;
                    while (x < r.w && src[x] != sh[x]) x++;
                    int cnt = x - s0;
                    for (int k = 0; k < cnt; k++) { dst[s0 + k] = sh[s0 + k] = src[s0 + k]; }
                }
                continue;
            }
#endif
            for (int x = 0; x < r.w; x++) dst[x] = src[x];
#if CONFIG_GFX_DELTA_FLIP
            if (shadow && dst_stride == W) {
                memcpy(shadow + (size_t)y * W + r.x, src, (size_t)r.w * 4);
            }
#endif
        }
    }
#if CONFIG_GFX_DELTA_FLIP
    if (shadow && dst_stride == W) shadow_ok = true;
#endif
    perf_add(PERF_FLIP, perf_tsc() - t0);
#endif
}

/* ================= modern rendering ================= */
void gfx_blit_argb(int x, int y, int w, int h, const uint32_t *src) {
    if (!cur) return;
    for (int j = 0; j < h; j++) {
        int py = y + j; if (py < 0 || (uint32_t)py >= chh) continue;
        for (int i = 0; i < w; i++) {
            int px = x + i; if (px < 0 || (uint32_t)px >= cw) continue;
            uint32_t s = src[j * w + i], a = s >> 24; if (!a) continue;
            uint32_t *d = &cur[(uint32_t)py * cw + (uint32_t)px];
            *d = a == 255 ? (s & 0xFFFFFF) : blend_inl(*d, s & 0xFFFFFF, a);
        }
    }
}
uint32_t gfx_blend(uint32_t d, uint32_t s, uint32_t a) { return blend_inl(d, s, a); }

static int glyph_index(unsigned char c) {
    if (c >= 32 && c <= 126) return c - 32;
    switch (c) { case 0xB1: return 95; case 0xD7: return 96; case 0xF7: return 97; case 0xB7: return 98; }
    return '?' - 32;
}

int gfx_text_width8(const char *s, int face) {
    if (face < 0 || face >= FONT_FACES) return 0;
    int pen = 0;
    for (; *s; s++) pen += font_glyphs[face][glyph_index((unsigned char)*s)].adv8;
    return pen;
}
int gfx_text_width(const char *s, int face) { return (gfx_text_width8(s, face) + 4) >> 3; }

void gfx_text_aa(int x, int y, const char *s, uint32_t color, int face) {
    if (!cur || face < 0 || face >= FONT_FACES) return;
    int pen = x * 8, base = y + font_ascent[face];
    for (; *s; s++) {
        const font_glyph_t *g = &font_glyphs[face][glyph_index((unsigned char)*s)];
        if (g->w) {
            int gx = ((pen + 4) >> 3) + g->bx, gy = base + g->by;
            const uint8_t *a = font_data + g->off;
            for (int j = 0; j < g->h; j++) {
                int py = gy + j;
                if (py < 0 || py >= (int)chh) continue;
                uint32_t *row = cur + (uint32_t)py * cw;
                for (int i = 0; i < g->w; i++) {
                    int px = gx + i;
                    uint8_t al = a[j * g->w + i];
                    if (al && px >= 0 && px < (int)cw) row[px] = gfx_blend(row[px], color, al);
                }
            }
        }
        pen += g->adv8;
    }
}

/* corner coverage tables: tab[r][j*r+i] = how much of pixel (i,j) of a top-left corner of radius r is inside the circle */
static uint8_t ctab[33][32 * 32];
static bool cdone[33];
static uint32_t isqrt(uint32_t v) {
    uint32_t r = 0, b = 1u << 30;
    while (b > v) b >>= 2;
    while (b) { if (v >= r + b) { v -= r + b; r = (r >> 1) + b; } else r >>= 1; b >>= 2; }
    return r;
}
static const uint8_t *corner_tab(int r) {
    if (!cdone[r]) {
        for (int j = 0; j < r; j++)
            for (int i = 0; i < r; i++) {
                int fx = 2 * r - 2 * i - 1, fy = 2 * r - 2 * j - 1;
                int dist16 = (int)isqrt((uint32_t)(fx * fx + fy * fy) * 64);
                int cov = r * 16 - dist16 + 8;
                if (cov < 0) cov = 0;
                if (cov > 16) cov = 16;
                ctab[r][j * r + i] = (uint8_t)(cov * 255 / 16);
            }
        cdone[r] = true;
    }
    return ctab[r];
}

static void span(uint32_t *row, int x0, int x1, uint32_t color, uint32_t a) {
    if (x0 < 0) x0 = 0;
    if (x1 > (int)cw) x1 = (int)cw;
    if (a >= 255) { for (int i = x0; i < x1; i++) row[i] = color; }
    else if (a) { for (int i = x0; i < x1; i++) row[i] = gfx_blend(row[i], color, a); }
}

void gfx_rrect(int x, int y, int w, int h, int r, uint32_t color, int alpha, int corners) {
    if (!cur || w <= 0 || h <= 0 || alpha <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r > 32) r = 32;
    const uint8_t *tab = r > 0 ? corner_tab(r) : NULL;
    for (int j = 0; j < h; j++) {
        int py = y + j;
        if (py < 0 || py >= (int)chh) continue;
        uint32_t *row = cur + (uint32_t)py * cw;
        bool top = j < r, bot = j >= h - r;
        if (!top && !bot) { span(row, x, x + w, color, (uint32_t)alpha); continue; }
        int jj = top ? j : h - 1 - j;
        int cl = top ? (corners & CORNER_TL) : (corners & CORNER_BL);
        int cr = top ? (corners & CORNER_TR) : (corners & CORNER_BR);
        int x0 = x + (cl ? r : 0), x1 = x + w - (cr ? r : 0);
        span(row, x0, x1, color, (uint32_t)alpha);
        if (cl) for (int i = 0; i < r; i++) { int px = x + i; if (px >= 0 && px < (int)cw) row[px] = gfx_blend(row[px], color, (uint32_t)(tab[jj * r + i] * alpha / 255)); }
        if (cr) for (int i = 0; i < r; i++) { int px = x + w - 1 - i; if (px >= 0 && px < (int)cw) row[px] = gfx_blend(row[px], color, (uint32_t)(tab[jj * r + i] * alpha / 255)); }
    }
}

/* soft drop shadow: darkness falls off quadratically with distance from the (offset) box. The window covers its own
   interior, so only the border band and the rounded-corner gaps (radius r) are drawn. */
static void shadow_col(int x, int y, int w, int h, int r, int dy, int spread, int alpha, uint32_t col) {
    if (!cur || spread < 1 || spread > 32) return;
    uint32_t fn[33];
    for (int d = 0; d <= spread; d++) { uint32_t t = (uint32_t)(spread - d) * 256 / (uint32_t)spread; fn[d] = t * t * 255 / 65536; }
    int by0 = y + dy, by1 = y + dy + h;
    for (int py = by0 - spread; py < by1 + spread; py++) {
        if (py < 0 || py >= (int)chh) continue;
        int dyv = py < by0 ? by0 - py : (py >= by1 ? py - by1 + 1 : 0);
        if (dyv > spread) continue;
        uint32_t fy = fn[dyv];
        bool side_only = py >= y + r && py < y + h - r;        /* rows where the window covers the whole interior */
        for (int pass = 0; pass < (side_only ? 2 : 1); pass++) {
            int x0 = side_only ? (pass == 0 ? x - spread : x + w) : x - spread;
            int x1 = side_only ? (pass == 0 ? x : x + w + spread) : x + w + spread;
            uint32_t *row = cur + (uint32_t)py * cw;
            for (int px = x0; px < x1; px++) {
                if (px < 0 || px >= (int)cw) continue;
                int dxv = px < x ? x - px : (px >= x + w ? px - (x + w) + 1 : 0);
                if (dxv > spread) continue;
                uint32_t a = (uint32_t)alpha * fn[dxv] * fy / (255 * 255);
                if (a) row[px] = gfx_blend(row[px], col, a);
            }
        }
    }
}

void gfx_shadow(int x, int y, int w, int h, int r, int dy, int spread, int alpha) { shadow_col(x, y, w, h, r, dy, spread, alpha, 0x000000); }
void gfx_glow(int x, int y, int w, int h, int r, int dy, int spread, int alpha, uint32_t color) { shadow_col(x, y, w, h, r, dy, spread, alpha, color); }

/* ---- v8.7 "Ember" primitives: gradients, rings, frosted glass, lines ---- */
static int rr_cov(int i, int j, int w, int h, int r) {          /* coverage 0..255 of pixel (i,j) inside a rounded rect w x h */
    if (i < 0 || j < 0 || i >= w || j >= h) return 0;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r > 32) r = 32;
    if (r <= 0) return 255;
    int ci = i < r ? i : (i >= w - r ? w - 1 - i : -1);
    int cj = j < r ? j : (j >= h - r ? h - 1 - j : -1);
    if (ci < 0 || cj < 0) return 255;
    return corner_tab(r)[cj * r + ci];
}

void gfx_rrect_grad(int x, int y, int w, int h, int r, uint32_t top, uint32_t bot, int alpha, int corners) {
    if (!cur || w <= 0 || h <= 0 || alpha <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r > 32) r = 32;
    for (int j = 0; j < h; j++) {
        int py = y + j;
        if (py < 0 || py >= (int)chh) continue;
        uint32_t u = h > 1 ? (uint32_t)j * 255 / (uint32_t)(h - 1) : 0;
        uint32_t c = gfx_blend(top, bot, u);
        uint32_t *row = cur + (uint32_t)py * cw;
        for (int i = 0; i < w; i++) {
            int px = x + i;
            if (px < 0 || px >= (int)cw) continue;
            int cv = 255;
            if (r > 0 && (j < r || j >= h - r) && (i < r || i >= w - r)) {
                bool left = i < r, topc = j < r;
                int need = topc ? (left ? CORNER_TL : CORNER_TR) : (left ? CORNER_BL : CORNER_BR);
                if (corners & need) cv = rr_cov(i, j, w, h, r);
            }
            uint32_t a = (uint32_t)(cv * alpha / 255);
            row[px] = a >= 255 ? c : gfx_blend(row[px], c, a);
        }
    }
}

/* ring of the given thickness just inside a rounded rect (thick = 1 gives a hairline border) */
void gfx_rrect_ring(int x, int y, int w, int h, int r, int thick, uint32_t color, int alpha) {
    if (!cur || w <= 2 * thick || h <= 2 * thick || alpha <= 0 || thick < 1) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r > 32) r = 32;
    for (int j = 0; j < h; j++) {
        int py = y + j;
        if (py < 0 || py >= (int)chh) continue;
        uint32_t *row = cur + (uint32_t)py * cw;
        int i0a = 0, i1a = w, i0b = 0, i1b = 0;                  /* column ranges worth visiting on this row */
        if (j < thick || j >= h - thick) { i0a = 0; i1a = w; }
        else if (j < r + thick || j >= h - r - thick) { i0a = 0; i1a = r + thick; i0b = w - r - thick; i1b = w; }
        else { i0a = 0; i1a = thick; i0b = w - thick; i1b = w; }
        for (int pass = 0; pass < 2; pass++) {
            int a0 = pass ? i0b : i0a, a1 = pass ? i1b : i1a;
            if (pass && a1 <= a0) break;
            if (pass && a0 < i1a) a0 = i1a;
            for (int i = a0; i < a1; i++) {
                int px = x + i;
                if (px < 0 || px >= (int)cw) continue;
                int outer = rr_cov(i, j, w, h, r);
                int inner = rr_cov(i - thick, j - thick, w - 2 * thick, h - 2 * thick, r > thick ? r - thick : 0);
                int cv = outer - inner;
                if (cv <= 0) continue;
                row[px] = gfx_blend(row[px], color, (uint32_t)(cv * alpha / 255));
            }
        }
    }
}

/* frosted glass: copy the pre-blurred wallpaper (screen-sized, same stride as the screen) into a rounded rect, then tint it */
void gfx_glass(int x, int y, int w, int h, int r, const uint32_t *blur, uint32_t tint, int tint_a) {
    if (!cur || !blur || w <= 0 || h <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r > 32) r = 32;
    for (int j = 0; j < h; j++) {
        int py = y + j;
        if (py < 0 || py >= (int)chh || py >= (int)H) continue;
        uint32_t *row = cur + (uint32_t)py * cw;
        const uint32_t *brow = blur + (uint32_t)py * W;
        bool edge = r > 0 && (j < r || j >= h - r);
        for (int i = 0; i < w; i++) {
            int px = x + i;
            if (px < 0 || px >= (int)cw || px >= (int)W) continue;
            uint32_t g = gfx_blend(brow[px], tint, (uint32_t)tint_a);
            if (edge && (i < r || i >= w - r)) row[px] = gfx_blend(row[px], g, (uint32_t)rr_cov(i, j, w, h, r));
            else row[px] = g;
        }
    }
}

/* one separable box-blur pass (horizontal or vertical) with edge clamping; call H then V, twice, for a soft gaussian-like blur */
void gfx_box_blur_ref(const uint32_t *src, uint32_t *dst, int w, int h, int rad, bool vertical) {
    int n = vertical ? h : w, lines = vertical ? w : h;
    int stride = vertical ? w : 1, lstride = vertical ? 1 : w, win = 2 * rad + 1;
    for (int l = 0; l < lines; l++) {
        const uint32_t *s = src + l * lstride;
        uint32_t *d = dst + l * lstride;
        int sr = 0, sg = 0, sb = 0;
        for (int k = -rad; k <= rad; k++) {
            int kk = k < 0 ? 0 : (k >= n ? n - 1 : k);
            uint32_t p = s[kk * stride];
            sr += (int)((p >> 16) & 255); sg += (int)((p >> 8) & 255); sb += (int)(p & 255);
        }
        for (int i = 0; i < n; i++) {
            d[i * stride] = RGB(sr / win, sg / win, sb / win);
            int a = i - rad, b = i + rad + 1;
            if (a < 0) a = 0;
            if (b >= n) b = n - 1;
            uint32_t pa = s[a * stride], pb = s[b * stride];
            sr += (int)((pb >> 16) & 255) - (int)((pa >> 16) & 255);
            sg += (int)((pb >> 8) & 255) - (int)((pa >> 8) & 255);
            sb += (int)(pb & 255) - (int)(pa & 255);
        }
    }
}


#define BLUR_MAXN 4096
/* one separable box-blur pass: running sums, divide by multiply-shift (exact for win <= 255). Output identical to gfx_box_blur_ref. */
void gfx_box_blur(const uint32_t *src, uint32_t *dst, int w, int h, int rad, bool vertical) {
    if (w <= 0 || h <= 0 || w > BLUR_MAXN || h > BLUR_MAXN || rad < 0 || rad > 120) { gfx_box_blur_ref(src, dst, w, h, rad, vertical); return; }
    int win = 2 * rad + 1;
    uint64_t rec = (1ull << 32) / (uint32_t)win + 1;
#define DIVW(x) ((uint32_t)(((uint64_t)(x) * rec) >> 32))
    if (!vertical) {
        for (int l = 0; l < h; l++) {
            const uint32_t *s = src + (uint32_t)l * (uint32_t)w;
            uint32_t *d = dst + (uint32_t)l * (uint32_t)w;
            uint32_t sr = 0, sg = 0, sb = 0;
            for (int k = -rad; k <= rad; k++) {
                int kk = k < 0 ? 0 : (k >= w ? w - 1 : k);
                uint32_t p = s[kk];
                sr += (p >> 16) & 255; sg += (p >> 8) & 255; sb += p & 255;
            }
            for (int i = 0; i < w; i++) {
                d[i] = RGB(DIVW(sr), DIVW(sg), DIVW(sb));
                int a = i - rad, b = i + rad + 1;
                if (a < 0) a = 0;
                if (b >= w) b = w - 1;
                uint32_t pa = s[a], pb = s[b];
                sr += ((pb >> 16) & 255) - ((pa >> 16) & 255);
                sg += ((pb >> 8) & 255) - ((pa >> 8) & 255);
                sb += (pb & 255) - (pa & 255);
            }
        }
    } else {                                                    /* row-major: one running sum per column, cache friendly */
        static uint32_t cr[BLUR_MAXN], cg[BLUR_MAXN], cb[BLUR_MAXN];
        for (int x = 0; x < w; x++) cr[x] = cg[x] = cb[x] = 0;
        for (int k = -rad; k <= rad; k++) {
            int kk = k < 0 ? 0 : (k >= h ? h - 1 : k);
            const uint32_t *s = src + (uint32_t)kk * (uint32_t)w;
            for (int x = 0; x < w; x++) { uint32_t p = s[x]; cr[x] += (p >> 16) & 255; cg[x] += (p >> 8) & 255; cb[x] += p & 255; }
        }
        for (int i = 0; i < h; i++) {
            uint32_t *d = dst + (uint32_t)i * (uint32_t)w;
            int a = i - rad, b = i + rad + 1;
            if (a < 0) a = 0;
            if (b >= h) b = h - 1;
            const uint32_t *sa = src + (uint32_t)a * (uint32_t)w, *sb2 = src + (uint32_t)b * (uint32_t)w;
            for (int x = 0; x < w; x++) {
                d[x] = RGB(DIVW(cr[x]), DIVW(cg[x]), DIVW(cb[x]));
                uint32_t pa = sa[x], pb = sb2[x];
                cr[x] += ((pb >> 16) & 255) - ((pa >> 16) & 255);
                cg[x] += ((pb >> 8) & 255) - ((pa >> 8) & 255);
                cb[x] += (pb & 255) - (pa & 255);
            }
        }
    }
#undef DIVW
}

/* anti-aliased line, 1 px wide (Wu) */
static void plot_a(int x, int y, uint32_t color, int cov, int alpha) {
    if (!cur || x < 0 || y < 0 || x >= (int)cw || y >= (int)chh || cov <= 0) return;
    uint32_t *p = cur + (uint32_t)y * cw + (uint32_t)x;
    *p = gfx_blend(*p, color, (uint32_t)(cov * alpha / 255));
}
void gfx_line(int x0, int y0, int x1, int y1, uint32_t color, int alpha) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1;
    bool steep = dy > dx;
    if (steep) { int t = x0; x0 = y0; y0 = t; t = x1; x1 = y1; y1 = t; }
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; }
    int ddx = x1 - x0, ddy = y1 - y0;
    for (int x = x0; x <= x1; x++) {
        int fy = ddx ? (y0 * 256) + (ddy * 256) * (x - x0) / ddx : y0 * 256;     /* y in 1/256 */
        int yi = fy >> 8, f = fy & 255;
        if (steep) { plot_a(yi, x, color, 255 - f, alpha); plot_a(yi + 1, x, color, f, alpha); }
        else       { plot_a(x, yi, color, 255 - f, alpha); plot_a(x, yi + 1, color, f, alpha); }
    }
}

/* blit an app canvas, rounding its bottom two corners so it fits inside a rounded window */
/* mean luma (0..255) of the draw buffer inside a rect, sampled every 8 px */
int gfx_mean_luma(int x, int y, int w, int h) {
    uint32_t sum = 0, n = 0;
    if (!cur) return 0;
    for (int j = y < 0 ? 0 : y; j < y + h && j < (int)chh; j += 8)
        for (int i = x < 0 ? 0 : x; i < x + w && i < (int)cw; i += 8) {
            uint32_t p = cur[(uint32_t)j * cw + (uint32_t)i];
            sum += (((p >> 16) & 255) * 77 + ((p >> 8) & 255) * 150 + (p & 255) * 29) >> 8; n++;
        }
    return n ? (int)(sum / n) : 0;
}

static uint32_t clear_bg, clear_card; static bool clear_on;   /* Glass: app background colours become see-through */
void gfx_set_clear_keys(bool on, uint32_t bg, uint32_t card) { clear_on = on; clear_bg = bg & 0xFFFFFF; clear_card = card & 0xFFFFFF; }
void gfx_blit_round_bottom(int x, int y, int w, int h, const uint32_t *src, int r) {
    if (!back) return;
    if (r > 32) r = 32;
    const uint8_t *tab = r > 0 ? corner_tab(r) : NULL;
    for (int j = 0; j < h; j++) {
        int dy = y + j;
        if (dy < 0 || dy >= (int)H) continue;
        for (int i = 0; i < w; i++) {
            int dx = x + i;
            if (dx < 0 || dx >= (int)W) continue;
            uint32_t px = src[(uint32_t)j * (uint32_t)w + (uint32_t)i];
            if (clear_on && ((px & 0xFFFFFF) == clear_bg || (px & 0xFFFFFF) == clear_card))
                px = gfx_blend(back[(uint32_t)dy * W + (uint32_t)dx], px, (px & 0xFFFFFF) == clear_bg ? 80 : 120);
            if (r && j >= h - r && (i < r || i >= w - r)) {
                int jj = h - 1 - j, ii = i < r ? i : w - 1 - i;
                px = gfx_blend(back[(uint32_t)dy * W + (uint32_t)dx], px, tab[jj * r + ii]);
            }
            back[(uint32_t)dy * W + (uint32_t)dx] = px;
        }
    }
}

void gfx_copy_to_back(const uint32_t *src) {
    if (!back) return;
    uint32_t *d = back, n = W * H, q = n >> 1;
    __asm__ volatile("cld; rep movsq" : "+D"(d), "+S"(src), "+c"(q) : : "memory");
    if (n & 1) *d = *src;
}
