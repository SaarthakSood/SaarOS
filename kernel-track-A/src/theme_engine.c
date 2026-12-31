/* SaarOS dynamic theme engine - see include/theme_engine.h. Integer maths only (OKLab by B. Ottosson, public domain). */
#include "kernel.h"
#include "system.h"
#include "theme_engine.h"
#include "theme_tables.h"
#define Q(x) ((int32_t)((x) * 65536.0 + ((x) < 0 ? -0.5 : 0.5)))
typedef struct { int32_t L, a, b; } lab_t;                    /* Q16 */
theme_pal_t th_pal = { 0x8B9CFF, 0x121218, 0xB4C0FF, 0xFFC86B, 0xFFE0A8, 0x15161C, 0x1E1F27, 0x2A2B35, 0x3B3C4A, 0x2E2F3A, 0x0E0F14, 0xF0F0F5, 0x989AAB, 0x8588A0 }; theme_src_t th_src; volatile uint32_t th_gen;
static int t_mode = TH_COMPLEMENTARY, t_hue = -1, t_cb, t_light;      /* user choices (persisted) */
static bool t_loaded;

static int32_t icbrt_q16(int64_t v) {                         /* cube root of a Q16 value, result Q16 */
    if (v <= 0) return 0;
    uint64_t t = (uint64_t)v << 32; uint32_t lo = 0, hi = 1u << 18;
    while (lo < hi) { uint32_t m = (lo + hi + 1) >> 1; if ((uint64_t)m * m * m <= t) lo = m; else hi = m - 1; }
    return (int32_t)lo;
}
static uint64_t isqrt64(uint64_t v) { uint64_t r = 0, b = 1ull << 62; while (b > v) b >>= 2; while (b) { if (v >= r + b) { v -= r + b; r = (r >> 1) + b; } else r >>= 1; b >>= 2; } return r; }
static lab_t rgb_to_lab(uint32_t rgb) {
    int64_t r = th_lin[(rgb >> 16) & 255], g = th_lin[(rgb >> 8) & 255], b = th_lin[rgb & 255];
    int32_t l = icbrt_q16((Q(0.4122214708) * r + Q(0.5363325363) * g + Q(0.0514459929) * b) >> 16);
    int32_t m = icbrt_q16((Q(0.2119034982) * r + Q(0.6806995451) * g + Q(0.1073969566) * b) >> 16);
    int32_t s = icbrt_q16((Q(0.0883024619) * r + Q(0.2817188376) * g + Q(0.6299787005) * b) >> 16);
    lab_t o;
    o.L = (int32_t)(((int64_t)Q(0.2104542553) * l + (int64_t)Q(0.7936177850) * m - (int64_t)Q(0.0040720468) * s) >> 16);
    o.a = (int32_t)(((int64_t)Q(1.9779984951) * l - (int64_t)Q(2.4285922050) * m + (int64_t)Q(0.4505937099) * s) >> 16);
    o.b = (int32_t)(((int64_t)Q(0.0259040371) * l + (int64_t)Q(0.7827717662) * m - (int64_t)Q(0.8086757660) * s) >> 16);
    return o;
}
static void lab_to_lin(lab_t c, int64_t *R, int64_t *G, int64_t *B) {
    int64_t l_ = c.L + (((int64_t)Q(0.3963377774) * c.a + (int64_t)Q(0.2158037573) * c.b) >> 16);
    int64_t m_ = c.L - (((int64_t)Q(0.1055613458) * c.a + (int64_t)Q(0.0638541728) * c.b) >> 16);
    int64_t s_ = c.L - (((int64_t)Q(0.0894841775) * c.a + (int64_t)Q(1.2914855480) * c.b) >> 16);
    int64_t l = ((l_ * l_ >> 16) * l_) >> 16, m = ((m_ * m_ >> 16) * m_) >> 16, s = ((s_ * s_ >> 16) * s_) >> 16;
    *R = ((int64_t)Q(4.0767416621) * l - (int64_t)Q(3.3077115913) * m + (int64_t)Q(0.2309699292) * s) >> 16;
    *G = (-(int64_t)Q(1.2684380046) * l + (int64_t)Q(2.6097574011) * m - (int64_t)Q(0.3413193965) * s) >> 16;
    *B = (-(int64_t)Q(0.0041960863) * l - (int64_t)Q(0.7034186147) * m + (int64_t)Q(1.7076147010) * s) >> 16;
}
static int enc8(int64_t v) {                                  /* linear Q16 -> nearest sRGB 0..255 (binary search in the decode table) */
    if (v <= 0) return 0;
    if (v >= 65536) return 255;
    int lo = 0, hi = 255; while (lo < hi) { int m = (lo + hi) / 2; if ((int64_t)th_lin[m] < v) lo = m + 1; else hi = m; }
    if (lo > 0 && v - (int64_t)th_lin[lo - 1] < (int64_t)th_lin[lo] - v) lo--;
    return lo;
}
static int sin_q15(int h10) {                                 /* sine of h10/10 degrees, Q15 */
    h10 %= 3600; if (h10 < 0) h10 += 3600;
    int sign = 1, x = h10;
    if (x >= 1800) { sign = -1; x -= 1800; }
    if (x > 900) x = 1800 - x;
    int i = x / 10, f = x % 10, v = th_sin[i] + (i < 90 ? (th_sin[i + 1] - th_sin[i]) * f / 10 : 0);
    return sign * v;
}
static int cos_q15(int h10) { return sin_q15(h10 + 900); }
static int atan2_h10(int64_t y, int64_t x) {                  /* angle of (x,y) in 1/10 degree, 0..3599 */
    if (!x && !y) return 0;
    int64_t ax = x < 0 ? -x : x, ay = y < 0 ? -y : y; int ang;
    #define AT(n, d) ({ int64_t t = (n) * 4096 / (d); int i = (int)(t >> 6), f = (int)(t & 63); i >= 64 ? 4500 : th_atan[i] + (th_atan[i + 1] - th_atan[i]) * f / 64; })
    if (ay <= ax) ang = AT(ay, ax); else ang = 9000 - AT(ax, ay);
    if (x < 0) ang = 18000 - ang;
    if (y < 0) ang = 36000 - ang;
    return ((ang + 5) / 10) % 3600;
}
static bool in_gamut(lab_t c) { int64_t R, G, B; lab_to_lin(c, &R, &G, &B); return R >= -260 && R <= 65536 + 260 && G >= -260 && G <= 65536 + 260 && B >= -260 && B <= 65536 + 260; }
static lab_t lch_to_lab(int L, int C, int h10) { lab_t o; int64_t c = (int64_t)C * 65536 / 1000; o.L = (int32_t)((int64_t)L * 65536 / 1000); o.a = (int32_t)(c * cos_q15(h10) >> 15); o.b = (int32_t)(c * sin_q15(h10) >> 15); return o; }
uint32_t theme_lch_to_rgb(int L, int C, int h10) {
    if (L < 0) L = 0;
    if (L > 1000) L = 1000;
    if (C < 0) C = 0;
    if (!in_gamut(lch_to_lab(L, C, h10))) { int lo = 0, hi = C; for (int i = 0; i < 11; i++) { int m = (lo + hi + 1) / 2; if (in_gamut(lch_to_lab(L, m, h10))) lo = m; else hi = m - 1; } C = lo; }
    int64_t R, G, B; lab_to_lin(lch_to_lab(L, C, h10), &R, &G, &B);
    return ((uint32_t)enc8(R) << 16) | ((uint32_t)enc8(G) << 8) | (uint32_t)enc8(B);
}
void theme_rgb_to_lch(uint32_t rgb, int *L, int *C, int *h10) {
    lab_t o = rgb_to_lab(rgb); int64_t c = (int64_t)isqrt64((uint64_t)((int64_t)o.a * o.a + (int64_t)o.b * o.b));
    if (L) *L = (int)(((int64_t)o.L * 1000 + 32768) >> 16);
    if (C) *C = (int)((c * 1000 + 32768) >> 16);
    if (h10) *h10 = atan2_h10(o.b, o.a);
}
static int lum_q16(uint32_t c) { return (int)((2126ll * th_lin[(c >> 16) & 255] + 7152ll * th_lin[(c >> 8) & 255] + 722ll * th_lin[c & 255]) / 10000); }
int theme_contrast_x100(uint32_t a, uint32_t b) { int x = lum_q16(a), y = lum_q16(b); if (x < y) { int t = x; x = y; y = t; } return (int)((int64_t)(x + 3277) * 100 / (y + 3277)); }

uint32_t theme_clamp(uint32_t fg, uint32_t bg, int min_x100) {     /* WCAG clamp in perceptual (OKLCH) space: lightness moves, hue stays, chroma is gamut-reduced */
    if (theme_contrast_x100(fg, bg) >= min_x100) return fg;
    int L, C, h, bl; theme_rgb_to_lch(fg, &L, &C, &h); theme_rgb_to_lch(bg, &bl, 0, 0);
    int d = L >= bl ? 8 : -8;                                                 /* away from the background */
    for (L += d; L >= 0 && L <= 1000; L += d) { uint32_t o = theme_lch_to_rgb(L, C, h); if (theme_contrast_x100(o, bg) >= min_x100) return o; }
    return theme_contrast_x100(0xFFFFFF, bg) >= theme_contrast_x100(0, bg) ? 0xFFFFFF : 0x000000;   /* shortcut: min_x100 > ~458 may be unreachable on mid-greys, then best of black/white */
}
uint32_t theme_on(uint32_t bg) { uint32_t dk = 0x121218, wh = 0xFFFFFF; return theme_clamp(theme_contrast_x100(dk, bg) >= theme_contrast_x100(wh, bg) ? dk : wh, bg, 450); }

/* ---------------- 1. dominant colours ---------------- */
#define NB 24                                                  /* 15-degree hue buckets */
void theme_analyze(const uint32_t *px, int w, int h) {
    static uint64_t W[NB], SC[NB]; static int64_t SA[NB], SB[NB], SL[NB]; static uint32_t N[NB];
    for (int k = 0; k < NB; k++) W[k] = SC[k] = N[k] = 0, SA[k] = SB[k] = SL[k] = 0;
    memset(&th_src, 0, sizeof th_src);
    if (!px || w < 1 || h < 1) return;
    int step = 1; while ((w / step) * (h / step) > 50000) step++;
    uint64_t sumL = 0; int total = 0;
    for (int y = 0; y < h; y += step) for (int x = 0; x < w; x += step) {
        lab_t o = rgb_to_lab(px[y * w + x]); total++;
        int Lm = (int)((int64_t)o.L * 1000 >> 16); sumL += (uint64_t)(Lm < 0 ? 0 : Lm);
        int Cm = (int)((int64_t)isqrt64((uint64_t)((int64_t)o.a * o.a + (int64_t)o.b * o.b)) * 1000 >> 16);
        if (Lm < 220 || Cm < 35) continue;                                          /* too dark / too grey to carry a hue */
        int lw = Lm < 550 ? (Lm - 150) / 40 : (1000 - Lm) / 45; if (lw < 1) lw = 1;
        uint64_t wgt = (uint64_t)(Cm * Cm / 16) * (uint64_t)lw;
        int k = atan2_h10(o.b, o.a) / 150; if (k >= NB) k = NB - 1;
        W[k] += wgt; SC[k] += wgt * (uint64_t)Cm; SA[k] += (int64_t)wgt * (o.a >> 4); SB[k] += (int64_t)wgt * (o.b >> 4); SL[k] += (int64_t)wgt * Lm; N[k]++;
    }
    th_src.samples = total; th_src.mean_l = total ? (int)(sumL / (uint64_t)total) : 0;
    #define SCORE(k) (W[((k) + NB) % NB] * 2 + W[((k) + NB - 1) % NB] + W[((k) + 1) % NB])
    int best = -1; uint64_t bs = 0;
    for (int k = 0; k < NB; k++) if (SCORE(k) > bs) { bs = SCORE(k); best = k; }
    if (best < 0) return;
    uint32_t nb = N[best] + N[(best + NB - 1) % NB] + N[(best + 1) % NB];
    if (nb * 100 < (uint32_t)total) return;                                         /* < 1 % coloured pixels: treat as neutral wallpaper */
    for (int pass = 0; pass < 2; pass++) {
        int c0 = best;
        if (pass == 1) {                                                           /* secondary: best bucket >= 60 degrees (4 buckets) from the primary */
            c0 = -1; uint64_t s2 = 0;
            for (int k = 0; k < NB; k++) { int d = (k - best + NB) % NB; if (d > NB / 2) d = NB - d; if (d >= 4 && SCORE(k) > s2) { s2 = SCORE(k); c0 = k; } }
            if (c0 < 0 || s2 * 20 < bs) break;                                     /* needs at least 5 % of the primary's weight */
        }
        int64_t A = 0, B = 0, L = 0; uint64_t Wt = 0, Cs = 0;
        for (int d = -1; d <= 1; d++) { int k = (c0 + d + NB) % NB; A += SA[k]; B += SB[k]; L += SL[k]; Wt += W[k]; Cs += SC[k]; }
        if (!Wt) break;
        int hue = atan2_h10(B, A), ch = (int)(Cs / Wt), li = (int)(L / (int64_t)Wt);
        if (pass == 0) { th_src.valid = 1; th_src.hue = hue; th_src.chroma = ch; th_src.light = li; }
        else { th_src.valid2 = 1; th_src.hue2 = hue; th_src.chroma2 = ch; }
    }
}

/* ---------------- 2. palette ---------------- */
static int cl(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static int cb_partner(int H) { H = ((H % 3600) + 3600) % 3600; return H >= 1700 && H < 3500 ? 800 : 2640; }   /* blue-half accent -> amber, otherwise -> blue; never the red<->green axis */
static uint32_t lch(int L, int C, int h) { return theme_lch_to_rgb(L, C, ((h % 3600) + 3600) % 3600); }
static uint32_t ensure(uint32_t fg, uint32_t bg, int min_x100, int hue, int C, int L) {   /* raise lightness until the pair passes */
    for (int i = 0; i < 40 && theme_contrast_x100(fg, bg) < min_x100; i++) { L += 12; fg = lch(L, C, hue); }
    return fg;
}
static uint32_t ensure_dark(uint32_t fg, uint32_t bg, int min_x100, int hue, int C, int L) {   /* Light appearance: lower lightness until the pair passes */
    for (int i = 0; i < 40 && theme_contrast_x100(fg, bg) < min_x100; i++) { L -= 12; fg = lch(L, C, hue); }
    return fg;
}
void theme_rebuild(void) {
    int H, Cs;
    if (t_hue >= 0) { H = t_hue * 10; Cs = th_src.valid ? th_src.chroma : 130; }
    else if (th_src.valid) { H = th_src.hue; Cs = th_src.chroma; }
    else { int dc; theme_rgb_to_lch(RGB(0x8B, 0x9C, 0xFF), 0, &dc, &H); Cs = dc; }      /* neutral wallpaper: the old periwinkle */
    int Ca = cl(Cs * 110 / 100, 110, 185);
    int o1 = t_mode == TH_COMPLEMENTARY ? 1800 : t_mode == TH_ANALOGOUS ? 300 : 1200;
    int o2 = t_mode == TH_COMPLEMENTARY ? 1800 : t_mode == TH_ANALOGOUS ? -300 : 2400;
    bool cb = t_cb && t_mode != TH_ANALOGOUS;                                            /* analogous partners are +-30 degrees: no red<->green pair to fix */
    if (cb) o1 = o2 = cb_partner(H) - H;
    theme_pal_t p;
    int LA = t_light ? 520 : 740, LB = t_light ? 420 : 850;                              /* Light: deeper accents so they hold >= 4.5:1 on white surfaces */
    p.acc = lch(LA, Ca, H); p.acc2 = lch(LB, Ca * 75 / 100, H);
    p.comp = lch(LA, Ca, H + o1); p.comp2 = (t_mode == TH_COMPLEMENTARY || cb) ? lch(LB, Ca * 75 / 100, H + o2) : lch(LA, Ca, H + o2);
    p.on = theme_on(p.acc);
    if (t_light) {                                                                       /* Light appearance: white cards on a soft grey body, charcoal text */
        int TL = 9;
        p.paper = lch(935, TL, H); p.surf = lch(968, TL, H); p.surf2 = lch(996, TL, H); p.tile = lch(928, TL + 2, H); p.tile_hov = lch(890, TL + 3, H); p.border = lch(868, TL + 2, H);
        p.text = lch(215, 14, H);
        p.muted = ensure_dark(lch(430, 20, H), p.tile, 450, H, 20, 430);
        p.faint = ensure_dark(lch(470, 20, H), p.surf2, 450, H, 20, 470);
        th_pal = p; th_acc = p.acc; th_acc2 = p.acc2; th_on = p.on;
        th_gen++;
        return;
    }
    int T = 14;                                                                          /* surface tint chroma (1/1000): barely there, keeps the neutral-dark design */
    p.paper = lch(155, T, H); p.surf = lch(190, T, H); p.surf2 = lch(238, T + 1, H); p.tile = lch(290, T + 2, H); p.tile_hov = lch(365, T + 3, H); p.border = lch(318, T + 2, H);
    p.text = lch(965, 6, H);
    p.muted = ensure(lch(740, 18, H), p.tile, 450, H, 18, 740);                          /* muted text must pass on tiles, faint on raised surfaces (WCAG AA 4.5) */
    p.faint = ensure(lch(640, 20, H), p.surf2, 450, H, 20, 640);
    th_pal = p; th_acc = p.acc; th_acc2 = p.acc2; th_on = p.on;
    th_gen++;
}

/* ---------------- 3. settings, persistence, API ---------------- */
static int t_glass;   /* Glass appearance: dark palette, clear panels */
static void save(void) { char b[32]; int n = t_light || t_glass ? ksnprintf(b, sizeof b, "SAART1 %d %d %d %d\n", t_mode, t_hue, t_cb, t_glass ? 2 : 1) : t_cb ? ksnprintf(b, sizeof b, "SAART1 %d %d 1\n", t_mode, t_hue) : ksnprintf(b, sizeof b, "SAART1 %d %d\n", t_mode, t_hue);   /* optional 3rd field = colour-blind safe, optional 4th = Light appearance */ if (ata_sectors() && fs_ready()) fs_write("theme.cfg", b, (uint32_t)n); }
void theme_load(void) {
    t_loaded = true;
    if (!ata_sectors() || !fs_ready()) return;
    char b[32]; int n = fs_read("theme.cfg", b, sizeof b - 1); if (n < 10) return; b[n] = 0;
    if (memcmp(b, "SAART1 ", 7)) return;
    int m = b[7] - '0'; if (m < 0 || m >= TH_MODES || b[8] != ' ') return;
    const char *q = b + 9; int neg = 0, v = 0; if (*q == '-') { neg = 1; q++; }
    if (*q < '0' || *q > '9') return;
    while (*q >= '0' && *q <= '9' && v < 1000) v = v * 10 + (*q++ - '0');
    if (neg) v = -1; else if (v > 359) return;
    t_mode = m; t_hue = v; t_cb = q[0] == ' ' && q[1] == '1'; t_light = q[0] == ' ' && (q[1] == '0' || q[1] == '1') && q[2] == ' ' && q[3] == '1';
    t_glass = q[0] == ' ' && (q[1] == '0' || q[1] == '1') && q[2] == ' ' && q[3] == '2';
}
int theme_mode(void) { return t_mode; }
int theme_manual_hue(void) { return t_hue; }
int theme_cb(void) { return t_cb; }
int theme_light(void) { return t_light; }
int theme_glass(void) { return t_glass; }
int theme_set_light(int on) { if (on < 0 || on > 2) return -1; t_light = on == 1; t_glass = on == 2; theme_rebuild(); gui_theme_apply(); save(); return on; }
int theme_set_cb(int on) { if (on != 0 && on != 1) return -1; t_cb = on; theme_rebuild(); gui_theme_apply(); save(); return on; }
int theme_env(const char **out, int max) {                    /* read-only, opt-in: apps that ignore these are not themed at all */
    static char e[3][40]; if (max < 3) return 0; if (!th_gen) theme_rebuild();
    ksnprintf(e[0], sizeof e[0], "SAAROS_ACCENT_COLOR=#%06x", th_pal.acc & 0xFFFFFF);
    ksnprintf(e[1], sizeof e[1], "SAAROS_ACCENT_ON=#%06x", th_pal.on & 0xFFFFFF);
    ksnprintf(e[2], sizeof e[2], "SAAROS_COLOR_SCHEME=%s", t_light ? "light" : "dark");
    for (int i = 0; i < 3; i++) out[i] = e[i];
    return 3;
}
int theme_set_mode(int m) { if (m < 0 || m >= TH_MODES) return -1; t_mode = m; theme_rebuild(); gui_theme_apply(); save(); return m; }
int theme_set_hue(int d) { if (d < -1 || d > 359) return -1; t_hue = d; theme_rebuild(); gui_theme_apply(); save(); return d; }
uint32_t theme_token(int tk) {
    const uint32_t *v = (const uint32_t *)&th_pal;
    if (tk == TK_GEN) return th_gen;
    if (tk == TK_LIGHT) return (uint32_t)t_light;
    if (tk < 0 || tk >= TK_GEN) return 0;
    if (!th_gen) theme_rebuild();
    return v[tk] & 0xFFFFFF;
}
int theme_hw(uint32_t arg) {                                 /* ops: 8 swatch rgb for hue, 9/10/11 hue of accent/comp/comp2; 0 mode, 1 set mode, 2 manual hue (-1 auto), 3 set hue (0xFFFF = auto), 4 primary hue deg, 5 primary chroma, 6 secondary hue deg (-1 none), 7 wallpaper has colour, 12 colour-blind safe, 13 set it, 14/15 text colour on partner / partner 2 */
    int op = (int)(arg >> 16), val = (int)(arg & 0xFFFF);
    switch (op) {
    case 0: return t_mode; case 1: return theme_set_mode(val);
    case 2: return t_hue; case 3: return theme_set_hue(val == 0xFFFF ? -1 : val);
    case 4: return (t_hue >= 0 ? t_hue * 10 : th_src.valid ? th_src.hue : 0) / 10;
    case 5: return th_src.valid ? th_src.chroma : 0;
    case 6: return th_src.valid2 ? th_src.hue2 / 10 : -1;
    case 7: return th_src.valid;
    case 8: return (int)theme_lch_to_rgb(740, 150, val * 10);                     /* swatch: the accent this hue would give (Settings) */
    case 9: case 10: case 11: { int h; theme_rgb_to_lch(op == 9 ? th_pal.acc : op == 10 ? th_pal.comp : th_pal.comp2, 0, 0, &h); return h / 10; }   /* hue of accent / partner / second partner, degrees */
    case 16: return t_glass ? 2 : t_light; case 17: return theme_set_light(val);                 /* appearance get / set (0 dark | 1 light | 2 glass) */
    case 12: return t_cb; case 13: return theme_set_cb(val);                     /* colour-blind safe get / set (0|1) */
    case 14: case 15: return (int)(theme_on(op == 14 ? th_pal.comp : th_pal.comp2) & 0xFFFFFF);   /* readable text colour on the partner / partner 2 button */
    default: return -1;
    }
}
