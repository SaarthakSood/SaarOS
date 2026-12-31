#include "kernel.h"

/* Tiny baseline-JPEG decoder (sequential Huffman, 8-bit, 1 or 3 components, any 1..2 sampling factors, restart markers).
 * Integer only (no FPU/SSE, no libgcc). Output pixels are 0x00RRGGBB, written top-left into an ow x oh buffer
 * (larger images are clipped). Progressive/arithmetic/12-bit files are refused: tools/mkwall.py always writes baseline. */

typedef struct { uint8_t bits[17]; uint8_t vals[256]; int mincode[17], maxcode[17], valptr[17]; bool ok; uint16_t lut[512]; } huff_t;   /* lut: 9-bit prefix -> (length << 8) | symbol, 0 = longer code */
typedef struct { int id, h, v, tq, td, ta, dc; } comp_t;

typedef struct {
    const uint8_t *p, *end;
    uint32_t acc; int nbits;           /* bit reader */
    bool hit_marker;
    uint16_t qt[4][64];                /* natural order */
    huff_t dc[4], ac[4];
    comp_t comp[3]; int ncomp, hmax, vmax;
    int width, height, restart;
} jd_t;

static const uint8_t zigzag[64] = {
     0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63
};

static void build_huff(huff_t *h) {
    int code = 0, k = 0;
    for (int l = 1; l <= 16; l++) {
        h->valptr[l] = k;
        h->mincode[l] = code;
        code += h->bits[l]; k += h->bits[l];
        h->maxcode[l] = h->bits[l] ? code - 1 : -1;
        code <<= 1;
    }
    for (int i = 0; i < 512; i++) h->lut[i] = 0;
    for (int l = 1; l <= 9; l++) {
        if (h->maxcode[l] < 0) continue;
        for (int c = h->mincode[l]; c <= h->maxcode[l]; c++) {
            int idx = h->valptr[l] + c - h->mincode[l];
            if (idx < 0 || idx > 255 || c >= (1 << l)) continue;
            int lo = c << (9 - l), hi = lo + (1 << (9 - l));
            for (int i = lo; i < hi && i < 512; i++) if (!h->lut[i]) h->lut[i] = (uint16_t)((l << 8) | h->vals[idx]);
        }
    }
    h->ok = true;
}

/* bit reader: refill whole bytes into a 32-bit accumulator (always >= 25 valid bits after fill; zeros are fed past the data / a marker) */
static inline void fill(jd_t *j) {
    while (j->nbits <= 24) {
        uint32_t b = 0;
        if (j->hit_marker || j->p >= j->end) { j->hit_marker = true; }       /* past the data: feed zeros */
        else {
            b = *j->p++;
            if (b == 0xFF) {
                uint8_t n = j->p < j->end ? *j->p : 0xD9;
                if (n == 0) j->p++;                                          /* stuffed zero */
                else { j->p--; j->hit_marker = true; b = 0; }                /* real marker: stop here */
            }
        }
        j->acc = (j->acc << 8) | b; j->nbits += 8;
    }
}
static inline int get_bits(jd_t *j, int n) {
    if (!n) return 0;
    fill(j);
    j->nbits -= n;
    return (int)((j->acc >> j->nbits) & ((1u << n) - 1));
}
static int extend(int v, int n) { return (n && v < (1 << (n - 1))) ? v - (1 << n) + 1 : v; }

static inline int decode_sym(jd_t *j, const huff_t *h) {
    fill(j);
    unsigned e = h->lut[(j->acc >> (j->nbits - 9)) & 511];
    if (e) { j->nbits -= (int)(e >> 8); return (int)(e & 255); }
    for (int l = 10; l <= 16; l++) {                                         /* rare long codes */
        int code = (int)((j->acc >> (j->nbits - l)) & ((1u << l) - 1));
        if (h->maxcode[l] >= 0 && code <= h->maxcode[l] && code >= h->mincode[l]) {
            j->nbits -= l;
            return h->vals[h->valptr[l] + code - h->mincode[l]];
        }
    }
    j->nbits -= 16;
    return -1;
}

/* IDCT: the classic 12-bit fixed-point version (same constants as jidctint / stb_image) */
#define F(x) (x)
#define IDCT_1D(s0, s1, s2, s3, s4, s5, s6, s7)                                      \
    int t0, t1, t2, t3, p1, p2, p3, p4, p5, x0, x1, x2, x3;                          \
    p2 = s2; p3 = s6; p1 = (p2 + p3) * F(2217);                                      \
    t2 = p1 + p3 * F(-7567); t3 = p1 + p2 * F(3135);                                 \
    p2 = s0; p3 = s4; t0 = (p2 + p3) * 4096; t1 = (p2 - p3) * 4096;                  \
    x0 = t0 + t3; x3 = t0 - t3; x1 = t1 + t2; x2 = t1 - t2;                          \
    t0 = s7; t1 = s5; t2 = s3; t3 = s1;                                              \
    p3 = t0 + t2; p4 = t1 + t3; p1 = t0 + t3; p2 = t1 + t2;                          \
    p5 = (p3 + p4) * F(4816);                                                        \
    t0 = t0 * F(1223); t1 = t1 * F(8410); t2 = t2 * F(12586); t3 = t3 * F(6149);     \
    p1 = p5 + p1 * F(-3685); p2 = p5 + p2 * F(-10497);                               \
    p3 = p3 * F(-8034); p4 = p4 * F(-1597);                                          \
    t3 += p1 + p4; t2 += p2 + p3; t1 += p2 + p4; t0 += p1 + p3;

static uint8_t clamp8(int v) { return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); }

static void idct_block(uint8_t *out, int stride, const int16_t *d) {
    int val[64], *v = val;
    for (int i = 0; i < 8; i++, d++, v++) {
        if (!d[8] && !d[16] && !d[24] && !d[32] && !d[40] && !d[48] && !d[56]) {
            int dc = d[0] * 4;
            v[0] = v[8] = v[16] = v[24] = v[32] = v[40] = v[48] = v[56] = dc;
        } else {
            IDCT_1D(d[0], d[8], d[16], d[24], d[32], d[40], d[48], d[56])
            x0 += 512; x1 += 512; x2 += 512; x3 += 512;
            v[0] = (x0 + t3) >> 10; v[56] = (x0 - t3) >> 10;
            v[8] = (x1 + t2) >> 10; v[48] = (x1 - t2) >> 10;
            v[16] = (x2 + t1) >> 10; v[40] = (x2 - t1) >> 10;
            v[24] = (x3 + t0) >> 10; v[32] = (x3 - t0) >> 10;
        }
    }
    v = val;
    for (int i = 0; i < 8; i++, v += 8, out += stride) {
        IDCT_1D(v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7])
        x0 += 65536 + (128 << 17); x1 += 65536 + (128 << 17); x2 += 65536 + (128 << 17); x3 += 65536 + (128 << 17);
        out[0] = clamp8((x0 + t3) >> 17); out[7] = clamp8((x0 - t3) >> 17);
        out[1] = clamp8((x1 + t2) >> 17); out[6] = clamp8((x1 - t2) >> 17);
        out[2] = clamp8((x2 + t1) >> 17); out[5] = clamp8((x2 - t1) >> 17);
        out[3] = clamp8((x3 + t0) >> 17); out[4] = clamp8((x3 - t0) >> 17);
    }
}

static bool decode_block(jd_t *j, comp_t *c, uint8_t *out, int stride) {
    int16_t coef[64];
    memset(coef, 0, sizeof(coef));
    const uint16_t *q = j->qt[c->tq];
    int s = decode_sym(j, &j->dc[c->td]);
    if (s < 0 || s > 11) return false;
    c->dc += extend(get_bits(j, s), s);
    coef[0] = (int16_t)(c->dc * q[0]);
    int maxk = 0;
    for (int k = 1; k < 64; ) {
        int rs = decode_sym(j, &j->ac[c->ta]);
        if (rs < 0) return false;
        int r = rs >> 4, sz = rs & 15;
        if (!sz) { if (r != 15) break; k += 16; continue; }
        k += r;
        if (k > 63) return false;
        coef[zigzag[k]] = (int16_t)(extend(get_bits(j, sz), sz) * q[zigzag[k]]);
        maxk = k;
        k++;
    }
    if (maxk == 0) {                       /* DC only (flat block): every sample equals the same value, exactly what idct_block would give */
        uint8_t v = clamp8((coef[0] * 4 * 4096 + 65536 + (128 << 17)) >> 17);
        for (int y = 0; y < 8; y++, out += stride) { out[0] = out[1] = out[2] = out[3] = out[4] = out[5] = out[6] = out[7] = v; }
        return true;
    }
    idct_block(out, stride, coef);
    return true;
}

static uint32_t u16(const uint8_t *p) { return ((uint32_t)p[0] << 8) | p[1]; }

/* Read the image size without decoding (SOF0/SOF1 only, same as jpeg_decode). */
bool jpeg_dims(const uint8_t *data, size_t len, int *w, int *h) {
    const uint8_t *p = data, *end = data + len;
    if (len < 4 || p[0] != 0xFF || p[1] != 0xD8) return false;
    p += 2;
    for (;;) {
        while (p < end && *p != 0xFF) p++;
        while (p < end && *p == 0xFF) p++;
        if (p >= end) return false;
        uint8_t m = *p++;
        if (m == 0xD9 || m == 0xDA) return false;
        if (m == 0x01 || (m >= 0xD0 && m <= 0xD8)) continue;
        if (p + 2 > end) return false;
        uint32_t seg = u16(p);
        if (seg < 2 || p + seg > end) return false;
        if (m == 0xC0 || m == 0xC1) {
            if (seg < 8) return false;
            *h = (int)u16(p + 3); *w = (int)u16(p + 5);
            return *w > 0 && *h > 0;
        }
        p += seg;
    }
}

bool jpeg_decode(const uint8_t *data, size_t len, uint32_t *out, int ow, int oh) {
    static jd_t j;                                           /* ~7 KiB: keep it off the kernel stack */
    memset(&j, 0, sizeof(j));
    const uint8_t *p = data, *end = data + len;
    if (len < 4 || p[0] != 0xFF || p[1] != 0xD8) return false;
    p += 2;
    bool have_sof = false;
    for (;;) {
        while (p < end && *p != 0xFF) p++;                   /* resync to a marker */
        while (p < end && *p == 0xFF) p++;
        if (p >= end) return false;
        uint8_t m = *p++;
        if (m == 0xD9) return false;                         /* EOI before any scan */
        if (m == 0x01 || (m >= 0xD0 && m <= 0xD8)) continue; /* standalone */
        if (p + 2 > end) return false;
        uint32_t seg = u16(p);
        if (seg < 2 || p + seg > end) return false;
        const uint8_t *s = p + 2, *se = p + seg;
        if (m == 0xDB) {                                     /* DQT */
            while (s < se) {
                int pq = *s >> 4, tq = *s & 15; s++;
                if (tq > 3 || s + (pq ? 128 : 64) > se) return false;
                for (int i = 0; i < 64; i++) { j.qt[tq][zigzag[i]] = pq ? (uint16_t)u16(s + 2 * i) : s[i]; }
                s += pq ? 128 : 64;
            }
        } else if (m == 0xC4) {                              /* DHT */
            while (s + 17 <= se) {
                int tc = *s >> 4, th = *s & 15; s++;
                if (th > 3 || tc > 1) return false;
                huff_t *h = tc ? &j.ac[th] : &j.dc[th];
                int total = 0;
                for (int i = 1; i <= 16; i++) { h->bits[i] = *s++; total += h->bits[i]; }
                if (total > 256 || s + total > se) return false;
                memcpy(h->vals, s, (size_t)total); s += total;
                build_huff(h);
            }
        } else if (m == 0xC0 || m == 0xC1) {                 /* SOF0/SOF1: baseline / extended sequential, 8-bit */
            if (se - s < 6 || s[0] != 8) return false;
            j.height = (int)u16(s + 1); j.width = (int)u16(s + 3); j.ncomp = s[5];
            if (!j.width || !j.height || (j.ncomp != 1 && j.ncomp != 3) || se - s < 6 + 3 * j.ncomp) return false;
            for (int i = 0; i < j.ncomp; i++) {
                comp_t *c = &j.comp[i];
                c->id = s[6 + 3 * i]; c->h = s[7 + 3 * i] >> 4; c->v = s[7 + 3 * i] & 15; c->tq = s[8 + 3 * i];
                if (c->h < 1 || c->h > 2 || c->v < 1 || c->v > 2 || c->tq > 3) return false;
                if (c->h > j.hmax) j.hmax = c->h;
                if (c->v > j.vmax) j.vmax = c->v;
            }
            have_sof = true;
        } else if (m == 0xC2 || (m >= 0xC3 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC)) {
            return false;                                    /* progressive / lossless / arithmetic: not supported */
        } else if (m == 0xDD) {                              /* DRI */
            if (se - s < 2) return false;
            j.restart = (int)u16(s);
        } else if (m == 0xDA) {                              /* SOS: entropy-coded data follows */
            if (!have_sof || se - s < 1 || s[0] != j.ncomp || se - s < 1 + 2 * j.ncomp) return false;
            for (int i = 0; i < j.ncomp; i++) {
                int id = s[1 + 2 * i], tt = s[2 + 2 * i], k;
                for (k = 0; k < j.ncomp && j.comp[k].id != id; k++) ;
                if (k == j.ncomp) return false;
                j.comp[k].td = tt >> 4; j.comp[k].ta = tt & 15;
                if (j.comp[k].td > 3 || j.comp[k].ta > 3 || !j.dc[j.comp[k].td].ok || !j.ac[j.comp[k].ta].ok) return false;
            }
            p = se;
            break;
        }
        p += seg;
    }

    j.p = p; j.end = end;
    int mcu_w = 8 * j.hmax, mcu_h = 8 * j.vmax;
    int mcus_x = (j.width + mcu_w - 1) / mcu_w, mcus_y = (j.height + mcu_h - 1) / mcu_h;
    uint8_t plane[3][256];                                   /* per-MCU samples of each component (max 16x16) */
    int pw[3];
    for (int i = 0; i < j.ncomp; i++) pw[i] = 8 * j.comp[i].h;

    static int cr_r[256], cb_b[256], cb_g[256], cr_g[256]; static bool ctab;      /* YCbCr->RGB terms, same formulas as before, per component value */
    if (!ctab) {
        for (int i = 0; i < 256; i++) {
            int v = i - 128;
            cr_r[i] = (91881 * v + 32768) >> 16; cb_b[i] = (116130 * v + 32768) >> 16;
            cb_g[i] = 22554 * v; cr_g[i] = 46802 * v;
        }
        ctab = true;
    }
    uint8_t xmap[3][16];                                     /* sample column of each component for every pixel column of an MCU */
    for (int i = 0; i < j.ncomp; i++) for (int px = 0; px < 16; px++) xmap[i][px] = (uint8_t)(px * j.comp[i].h / j.hmax);

    int until_restart = j.restart;
    for (int my = 0; my < mcus_y; my++) {
        for (int mx = 0; mx < mcus_x; mx++) {
            if (j.restart && until_restart == 0) {           /* expect RSTn: realign and reset predictors */
                j.nbits = 0; j.acc = 0; j.hit_marker = false;
                while (j.p + 1 < j.end && !(j.p[0] == 0xFF && j.p[1] >= 0xD0 && j.p[1] <= 0xD7)) j.p++;
                if (j.p + 1 < j.end) j.p += 2;
                for (int i = 0; i < j.ncomp; i++) j.comp[i].dc = 0;
                until_restart = j.restart;
            }
            for (int i = 0; i < j.ncomp; i++) {
                comp_t *c = &j.comp[i];
                for (int by = 0; by < c->v; by++)
                    for (int bx = 0; bx < c->h; bx++)
                        if (!decode_block(&j, c, &plane[i][by * 8 * pw[i] + bx * 8], pw[i])) return false;
            }
            if (j.restart) until_restart--;
            int x_lim = mcu_w;
            if (mx * mcu_w + x_lim > ow) x_lim = ow - mx * mcu_w;
            if (mx * mcu_w + x_lim > j.width) x_lim = j.width - mx * mcu_w;
            for (int py = 0; py < mcu_h; py++) {
                int y = my * mcu_h + py;
                if (y >= oh || y >= j.height) break;
                uint32_t *orow = out + (uint32_t)y * (uint32_t)ow + (uint32_t)(mx * mcu_w);
                const uint8_t *yr = plane[0] + (py * j.comp[0].v / j.vmax) * pw[0];
                if (j.ncomp == 1) {
                    for (int px = 0; px < x_lim; px++) { uint32_t Y = yr[px * j.comp[0].h / j.hmax]; orow[px] = RGB(Y, Y, Y); }
                    continue;
                }
                const uint8_t *br = plane[1] + (py * j.comp[1].v / j.vmax) * pw[1], *rr = plane[2] + (py * j.comp[2].v / j.vmax) * pw[2];
                for (int px = 0; px < x_lim; px++) {
                    int Y = yr[xmap[0][px]], cb = br[xmap[1][px]], cr = rr[xmap[2][px]];
                    orow[px] = RGB(clamp8(Y + cr_r[cr]), clamp8(Y - ((cb_g[cb] + cr_g[cr] + 32768) >> 16)), clamp8(Y + cb_b[cb]));
                }
            }
        }
    }
    return true;
}
