#include "kernel.h"

/* Wallpapers: index 0 is the built-in procedural "Aurora"; 1..wall_count are the JPEGs embedded from assets/wall/ (see tools/mkwall.py).
 * The choice is saved as one byte in SaarFS ("wall.cfg") when a disk is present and restored at the next desktop start. */
typedef struct { const char *name; const uint8_t *start, *end; } wall_t;
extern const uint32_t wall_count;
extern const wall_t wall_table[];

static int current;

int wallpaper_count(void) { return 1 + (int)wall_count; }
int wallpaper_current(void) { return current; }

bool wallpaper_name(int idx, char *name32) {
    if (idx < 0 || idx >= wallpaper_count()) return false;
    const char *n = idx == 0 ? "Aurora" : wall_table[idx - 1].name;
    memset(name32, 0, WALL_NAME_MAX);
    for (int i = 0; i < WALL_NAME_MAX - 1 && n[i]; i++) name32[i] = n[i];
    return true;
}

/* ---- scaling engine: decode once at native size, then map to the screen in Fill / Fit / Stretch (16.16 fixed point, no FPU) ---- */
static int mode = WP_FILL;
int wallpaper_mode(void) { return mode; }

static void free_frames(uint32_t base, uint32_t n) { for (uint32_t i = 0; i < n; i++) pmm_free_frame(base + i * 4096); }

/* One destination pixel: bilinear when magnifying, area average when shrinking. fx/fy = source position (16.16) of the pixel's top-left, sx/sy = source step. */
static uint32_t wp_px(const uint32_t *src, int iw, int ih, int64_t fx, int64_t fy, int32_t sx, int32_t sy) {
    if (sx <= 65536 && sy <= 65536) {
        int32_t cx = (int32_t)(fx + sx / 2 - 32768), cy = (int32_t)(fy + sy / 2 - 32768);
        if (cx < 0) cx = 0;
        if (cy < 0) cy = 0;
        int x0 = cx >> 16, y0 = cy >> 16, x1 = x0 + 1 < iw ? x0 + 1 : iw - 1, y1 = y0 + 1 < ih ? y0 + 1 : ih - 1;
        if (x0 >= iw) x0 = iw - 1;
        if (y0 >= ih) y0 = ih - 1;
        uint32_t ax = ((uint32_t)cx & 0xFFFF) >> 8, ay = ((uint32_t)cy & 0xFFFF) >> 8;
        uint32_t top = gfx_blend(src[y0 * iw + x0], src[y0 * iw + x1], ax), bot = gfx_blend(src[y1 * iw + x0], src[y1 * iw + x1], ax);
        return gfx_blend(top, bot, ay);
    }
    int x0 = (int)(fx >> 16), y0 = (int)(fy >> 16);
    int x1 = (int)((fx + sx + 65535) >> 16), y1 = (int)((fy + sy + 65535) >> 16);
    if (x1 <= x0) x1 = x0 + 1;
    if (y1 <= y0) y1 = y0 + 1;
    if (x1 > iw) x1 = iw;
    if (y1 > ih) y1 = ih;
    if (x0 >= x1) x0 = x1 - 1;
    if (y0 >= y1) y0 = y1 - 1;
    uint32_t r = 0, g = 0, b = 0, n = (uint32_t)((x1 - x0) * (y1 - y0));
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) { uint32_t c = src[y * iw + x]; r += (c >> 16) & 255; g += (c >> 8) & 255; b += c & 255; }
    return ((r / n) << 16) | ((g / n) << 8) | (b / n);
}

static uint32_t wp_edge_color(const uint32_t *src, int iw, int ih) {      /* Fit: letterbox colour = darkened average of the image border */
    uint32_t r = 0, g = 0, b = 0, n = 0;
    for (int i = 0; i < iw; i += 8) for (int k = 0; k < 2; k++) { uint32_t c = src[(k ? ih - 1 : 0) * iw + i]; r += (c >> 16) & 255; g += (c >> 8) & 255; b += c & 255; n++; }
    for (int i = 0; i < ih; i += 8) for (int k = 0; k < 2; k++) { uint32_t c = src[i * iw + (k ? iw - 1 : 0)]; r += (c >> 16) & 255; g += (c >> 8) & 255; b += c & 255; n++; }
    return (((r / n) * 6 / 10) << 16) | (((g / n) * 6 / 10) << 8) | ((b / n) * 6 / 10);
}

/* src image iw x ih -> out dw x dh. Pure function of its inputs (host/selftest friendly). */
static void wp_scale(const uint32_t *src, int iw, int ih, uint32_t *out, int dw, int dh, int m) {
    int32_t sx = (int32_t)(((uint32_t)iw << 16) / (uint32_t)dw), sy = (int32_t)(((uint32_t)ih << 16) / (uint32_t)dh);
    int64_t ox = 0, oy = 0; int rx = 0, ry = 0, rw = dw, rh = dh;           /* ox/oy: source offset (16.16); rx..: destination rectangle */
    if (m == WP_FILL) {
        int32_t st = sx < sy ? sx : sy; sx = sy = st;
        ox = (((int64_t)iw << 16) - (int64_t)dw * st) / 2; oy = (((int64_t)ih << 16) - (int64_t)dh * st) / 2;
    } else if (m == WP_FIT) {
        int32_t st = sx > sy ? sx : sy; sx = sy = st;
        rw = (int)(((uint32_t)iw << 16) / (uint32_t)st); rh = (int)(((uint32_t)ih << 16) / (uint32_t)st);
        if (rw > dw) rw = dw;
        if (rh > dh) rh = dh;
        if (rw < 1) rw = 1;
        if (rh < 1) rh = 1;
        rx = (dw - rw) / 2; ry = (dh - rh) / 2;
        uint32_t bg = wp_edge_color(src, iw, ih);
        for (int i = 0; i < dw * dh; i++) out[i] = bg;
    }
    if (sx <= 65536 && sy <= 65536 && rw <= 4096) {
        /* magnifying: bilinear with the x taps computed once per column and the horizontal pass cached per source line
         * (consecutive destination rows share source lines). Same arithmetic as wp_px => identical pixels. */
        static struct { uint16_t x0, x1; uint8_t a; } xt[4096];
        static uint32_t hl[2][4096];
        int tag[2] = { -1, -1 };
        for (int x = 0; x < rw; x++) {
            int32_t cx = (int32_t)((ox + (int64_t)x * sx) + sx / 2 - 32768);
            if (cx < 0) cx = 0;
            int x0 = cx >> 16, x1 = x0 + 1 < iw ? x0 + 1 : iw - 1;
            if (x0 >= iw) x0 = iw - 1;
            xt[x].x0 = (uint16_t)x0; xt[x].x1 = (uint16_t)x1; xt[x].a = (uint8_t)(((uint32_t)cx & 0xFFFF) >> 8);
        }
        for (int y = 0; y < rh; y++) {
            int32_t cy = (int32_t)((oy + (int64_t)y * sy) + sy / 2 - 32768);
            if (cy < 0) cy = 0;
            int y0 = cy >> 16, y1 = y0 + 1 < ih ? y0 + 1 : ih - 1;
            if (y0 >= ih) y0 = ih - 1;
            uint32_t ay = ((uint32_t)cy & 0xFFFF) >> 8;
            int want[2] = { y0, y1 }, slot[2] = { -1, -1 };
            for (int k = 0; k < 2; k++) {                       /* find or build the two horizontally-blended source lines */
                if (tag[0] == want[k]) slot[k] = 0;
                else if (tag[1] == want[k]) slot[k] = 1;
                else {
                    int sl = (k == 1 && slot[0] == 0) ? 1 : (k == 1 && slot[0] == 1) ? 0 : (tag[0] == want[1] ? 1 : 0);
                    const uint32_t *srow = src + (uint32_t)want[k] * (uint32_t)iw;
                    uint32_t *dl = hl[sl];
                    for (int x = 0; x < rw; x++) dl[x] = blend_inl(srow[xt[x].x0], srow[xt[x].x1], xt[x].a);
                    tag[sl] = want[k]; slot[k] = sl;
                }
            }
            const uint32_t *top = hl[slot[0]], *bt = hl[slot[1]];
            uint32_t *o = out + (uint32_t)(ry + y) * (uint32_t)dw + (uint32_t)rx;
            if (ay == 0) for (int x = 0; x < rw; x++) o[x] = top[x];
            else for (int x = 0; x < rw; x++) o[x] = blend_inl(top[x], bt[x], ay);
        }
        return;
    }
    for (int y = 0; y < rh; y++)
        for (int x = 0; x < rw; x++)
            out[(ry + y) * dw + rx + x] = wp_px(src, iw, ih, ox + (int64_t)x * sx, oy + (int64_t)y * sy, sx, sy);
}
bool wallpaper_scale_test(const uint32_t *src, int iw, int ih, uint32_t *out, int dw, int dh, int m) {
    if (iw <= 0 || ih <= 0 || dw <= 0 || dh <= 0 || iw > 4096 || ih > 4096 || dw > 4096 || dh > 4096 || m < 0 || m >= WP_MODES) return false;
    wp_scale(src, iw, ih, out, dw, dh, m);
    return true;
}

bool wallpaper_render(int idx, uint32_t *out, int w, int h) {
    if (idx <= 0 || idx > (int)wall_count || w <= 0 || h <= 0) return false;
    const wall_t *t = &wall_table[idx - 1];
    int iw, ih;
    uint64_t t0 = perf_tsc();
    if (!jpeg_dims(t->start, (size_t)(t->end - t->start), &iw, &ih) || iw > 4096 || ih > 4096) return false;   /* oversize / unsupported: caller draws Aurora */
    uint32_t fr = ((uint32_t)iw * (uint32_t)ih * 4 + 4095) / 4096, base = pmm_alloc_contiguous(fr);
    if (!base) return false;
    uint32_t *src = (uint32_t *)(uintptr_t)base;
    uint64_t t1 = perf_tsc();
    bool ok = jpeg_decode(t->start, (size_t)(t->end - t->start), src, iw, ih);
    uint64_t t2 = perf_tsc();
    perf_add(PERF_JPEG, t2 - t1);
    if (ok) wp_scale(src, iw, ih, out, w, h, mode);
    perf_add(PERF_SCALE, perf_tsc() - t2);
    free_frames(base, fr);
    perf_add(PERF_WALL, perf_tsc() - t0);
    return ok;
}

static void save_cfg(void) {
    uint8_t b[2] = { (uint8_t)current, (uint8_t)mode };
    if (ata_sectors() && fs_ready()) fs_write("wall.cfg", b, 2);
}

void wallpaper_load_saved(void) {
    uint8_t b[2] = { 0, 0 };
    if (!ata_sectors() || !fs_ready()) return;
    int n = fs_read("wall.cfg", b, 2);
    if (n < 1) return;
    if (b[0] < wallpaper_count()) current = b[0];
    if (n >= 2 && b[1] < WP_MODES) mode = b[1];
}

int wallpaper_set(int idx) {
    if (idx < 0 || idx >= wallpaper_count()) return -1;
    current = idx;
    gui_wallpaper_apply();                                       /* no-op when the desktop is not running */
    save_cfg();
    return idx;
}

int wallpaper_set_mode(int m) {
    if (m < 0 || m >= WP_MODES) return -1;
    mode = m;
    gui_wallpaper_apply();
    save_cfg();
    return m;
}
