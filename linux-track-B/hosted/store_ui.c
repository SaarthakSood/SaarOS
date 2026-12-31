/* SaarOS App Store window (hosted desktop). Layout ported from the SaarOS Store web design (Base44 "NovaMarket" export): top bar (logo, Discover / Browse /
 * Installed / Updates pills, search, avatar), Discover page (hero, featured card, category chips, maintainer picks, new list), Browse grid with chips, detail page.
 * Palette = the web design's tokens (dark, amber accent). Every clickable area is registered in hit[] while drawing, so drawing and hit-testing cannot drift apart.
 * Data: host_store.c (catalog + installed + installs). */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdbool.h>
#include "kernel.h"
#include "theme_engine.h"
#include "theme.h"
extern uint32_t th_acc, th_acc2, th_on;
int gui_ext_open(const char *name, const char *title, int w, int h);
uint32_t *gui_ext_canvas(int s, int *w, int *h);
bool gui_ext_event(int s, gui_event_t *e);
void gui_ext_dirty(void);
void gui_ext_close(int s);
bool gui_ext_focused(int s);
int gui_ext_max_w(void); int gui_ext_max_h(void);
const uint32_t *host_store_icon(int i);
int host_store_count(void); const char *host_store_name(int); const char *host_store_category(int); const char *host_store_desc(int);
int host_store_state(int); int host_store_action(int); int host_store_remove(int);
const char *host_store_version(int); int host_store_size_mb(int); const char *host_store_developer(int); const char *host_store_license(int);
const char *host_store_homepage(int); const char *host_store_permissions(int); const char *host_store_id(int);
#define FACE_BODY 0
#define FACE_BOLD 1
#define FACE_LARGE 2
/* tokens from the web design (hsl -> rgb) */
/* Store palette = the theme engine's tokens: dark neutrals tinted by the wallpaper hue (a bit deeper than the desktop so the Store keeps its own look),
 * accent = the HARMONY PARTNER colour (complementary / analogous / triadic), so the Store never looks like HexoShield, which uses the primary accent. */
extern theme_pal_t th_pal;
static uint32_t st_dim(uint32_t c, int pct) { return RGB(((c >> 16) & 255) * (100 - pct) / 100, ((c >> 8) & 255) * (100 - pct) / 100, (c & 255) * (100 - pct) / 100); }
#define S_BG     st_dim(th_pal.paper, 30)
#define S_CARD   st_dim(th_pal.surf, 22)
#define S_SEC    th_pal.surf2
#define S_ACCENT st_dim(th_pal.tile, 22)
#define S_BORDER st_dim(th_pal.border, 18)
#define S_FG     th_pal.text
#define S_MUTED  th_pal.muted
#define S_PRIM   th_pal.comp
#define S_ON     (theme_contrast_x100(RGB(0x09, 0x0B, 0x10), th_pal.comp) >= theme_contrast_x100(0xFFFFFF, th_pal.comp) ? RGB(0x09, 0x0B, 0x10) : 0xFFFFFF)
enum { NAV_H = 56, PADX = 28, MAXW = 980, GAP = 14, CARD_H = 124, ROW_H = 54, CHIP_H = 32, BTN_H = 38, MAXHIT = 320 };
enum { V_DISCOVER = 0, V_BROWSE = 1, V_INSTALLED = 2, V_UPDATES = 3 };
enum { H_NAV, H_APP, H_CHIP, H_BACK, H_ACT, H_REMOVE, H_BROWSE, H_SEARCH, H_SORT };
static const char *const view_name[4] = { "Discover", "Browse", "Installed", "Updates" };
static int slot = -1, cw, ch;
static int view = V_DISCOVER, sel_cat = 0;   /* sel_cat: 0 = all apps, 1.. = cats[sel_cat - 1] */
static char query[32]; static int qlen;
static int scroll, content_h;
static int mx = -1, my = -1, last_sig = -1;
static char cats[10][24]; static int ncats;
static int visible_idx[64], nvis;
static uint32_t phase;
static int sort_mode;                          /* 0 = A-Z (catalogue order), 1 = largest first */
static int fk = -1, fa;                        /* keyboard focus (Tab): hit kind + arg, fk < 0 = none */
static int detail = -1;                       /* catalogue index of the app whose detail page is open, -1 = none */
static struct { int x, y, w, h, kind, arg; } hit[MAXHIT]; static int nhit;

static uint32_t mix(uint32_t a, uint32_t b, int pct) {                 /* pct of b over a */
    uint32_t r = ((a >> 16 & 255) * (100 - pct) + (b >> 16 & 255) * pct) / 100, g = ((a >> 8 & 255) * (100 - pct) + (b >> 8 & 255) * pct) / 100, bl = ((a & 255) * (100 - pct) + (b & 255) * pct) / 100;
    return (r << 16) | (g << 8) | bl;
}
static bool in(int px, int py, int x, int y, int w, int h) { return px >= x && py >= y && px < x + w && py < y + h; }
static bool ci_has(const char *h, const char *n) {
    if (!*n) return true;
    for (; *h; h++) { int i = 0; while (n[i] && h[i] && ((h[i] | 32) == (n[i] | 32))) i++; if (!n[i]) return true; }
    return false;
}
static void build_cats(void) {
    ncats = 0;
    for (int i = 0; i < host_store_count(); i++) {
        const char *c = host_store_category(i); int k;
        for (k = 0; k < ncats; k++) if (!strcmp(cats[k], c)) break;
        if (k == ncats && ncats < 10) snprintf(cats[ncats++], sizeof cats[0], "%s", c);
    }
}
static void refilter(void) {
    nvis = 0;
    for (int i = 0; i < host_store_count() && nvis < 64; i++) {
        bool in_cat = sel_cat == 0 || !strcmp(host_store_category(i), cats[sel_cat - 1]);
        bool in_view = view != V_INSTALLED || host_store_state(i) == 1;
        if (in_cat && in_view && (ci_has(host_store_name(i), query) || ci_has(host_store_desc(i), query))) visible_idx[nvis++] = i;
    }
    if (sort_mode == 1) for (int a = 1; a < nvis; a++) { int v = visible_idx[a], b = a - 1; while (b >= 0 && host_store_size_mb(visible_idx[b]) < host_store_size_mb(v)) { visible_idx[b + 1] = visible_idx[b]; b--; } visible_idx[b + 1] = v; }   /* stable insertion sort */
}
static void clamp_scroll(void) { int m = content_h - (ch - NAV_H); if (m < 0) m = 0; if (scroll > m) scroll = m; if (scroll < 0) scroll = 0; }
static void ellipsize(char *dst, int cap, const char *src, int maxw, int face) {
    snprintf(dst, (size_t)cap, "%s", src); size_t n = strlen(dst);
    if (gfx_text_width(dst, face) <= maxw) return;
    while (n > 1) { dst[--n] = 0; if (gfx_text_width(dst, face) + gfx_text_width("...", face) <= maxw) break; }
    strncat(dst, "...", (size_t)cap - strlen(dst) - 1);
}
static void upper(char *dst, int cap, const char *s) { int i = 0; for (; s[i] && i < cap - 1; i++) dst[i] = (s[i] >= 'a' && s[i] <= 'z') ? (char)(s[i] - 32) : s[i]; dst[i] = 0; }
static uint32_t tile_col(const char *name) {                            /* stable colour per app (letter tile fallback) */
    uint32_t h = 5381; for (const char *p = name; *p; p++) h = h * 33 + (uint8_t)*p;
    static const uint32_t pal[6] = { RGB(0xD2, 0x94, 0x56), RGB(0x5E, 0xEA, 0xD4), RGB(0xFF, 0xC8, 0x6B), RGB(0xFF, 0x7A, 0x9A), RGB(0xB8, 0x9C, 0xFF), RGB(0x7B, 0xB4, 0xFF) };
    return pal[h % 6];
}
static void addhit(int x, int y, int w, int h, int kind, int arg) {
    if (nhit >= MAXHIT || (y + h <= NAV_H && kind != H_NAV && kind != H_SEARCH) || y >= ch) return;
    hit[nhit].x = x; hit[nhit].y = y; hit[nhit].w = w; hit[nhit].h = h; hit[nhit].kind = kind; hit[nhit].arg = arg; nhit++;
}
static void box_icon(int x, int y, uint32_t c) { gfx_rrect_ring(x, y, 11, 11, 3, 1, c, 255); gfx_line(x, y + 4, x + 10, y + 4, c, 255); }   /* small package glyph */
static void text_c(int cx, int y, const char *s, uint32_t col, int face) { gfx_text_aa(cx - gfx_text_width(s, face) / 2, y, s, col, face); }

/* app logo (store-icons.bin) scaled to sz; no logo -> letter tile */
static void tile(int x, int y, int sz, int i) {
    const uint32_t *ic = host_store_icon(i); int rad = sz >= 56 ? 18 : 11;
    gfx_rrect(x, y, sz, sz, rad, S_SEC, 255, CORNER_ALL); gfx_rrect_ring(x, y, sz, sz, rad, 1, S_BORDER, 255);
    if (ic) {
        if (sz == 44) gfx_blit_argb(x, y, 44, 44, ic);
        else { static uint32_t big[96 * 96]; int s = sz > 96 ? 96 : sz; for (int yy = 0; yy < s; yy++) for (int xx = 0; xx < s; xx++) big[yy * s + xx] = ic[(yy * 44 / s) * 44 + xx * 44 / s]; gfx_blit_argb(x, y, s, s, big); }
    } else {
        uint32_t tc = tile_col(host_store_name(i)); gfx_rrect_grad(x + 3, y + 3, sz - 6, sz - 6, rad - 2, mix(tc, 0xFFFFFF, 14), mix(tc, 0x000000, 30), 255, CORNER_ALL);
        char mono[2] = { host_store_name(i)[0], 0 }; text_c(x + sz / 2, y + sz / 2 - 10, mono, RGB(0x12, 0x12, 0x18), sz >= 56 ? FACE_LARGE : FACE_BOLD);
    }
}
/* word wrap, at most `maxl` lines (last one ends in "..." when text is left); returns y after the last line */
static int wrap(int x, int y, int maxw, const char *s, uint32_t col, int maxl, int step) {
    char line[160] = ""; int n = 0, lines = 0; const char *p = s;
    while (*p && lines < maxl) {
        const char *e = p; while (*e && *e != ' ') e++;
        char word[80]; int wl = (int)(e - p); if (wl > 79) wl = 79; memcpy(word, p, (size_t)wl); word[wl] = 0;
        char trial[160]; snprintf(trial, sizeof trial, "%s%s%s", line, n ? " " : "", word);
        if (n && gfx_text_width(trial, FACE_BODY) > maxw) {
            if (lines == maxl - 1) { snprintf(trial, sizeof trial, "%s ...", line); ellipsize(line, sizeof line, trial, maxw, FACE_BODY); gfx_text_aa(x, y, line, col, FACE_BODY); return y + step; }
            gfx_text_aa(x, y, line, col, FACE_BODY); y += step; lines++; line[0] = 0; n = 0; continue;
        }
        snprintf(line, sizeof line, "%s", trial); n = 1; p = *e ? e + 1 : e;
    }
    if (n && lines < maxl) { char t[160]; ellipsize(t, sizeof t, line, maxw, FACE_BODY); gfx_text_aa(x, y, t, col, FACE_BODY); y += step; }
    return y;
}
static int chip(int x, int y, const char *label, bool active, int kind, int arg) {
    int w = gfx_text_width(label, FACE_BODY) + 30; bool hot = in(mx, my, x, y, w, CHIP_H) && my > NAV_H;
    gfx_rrect(x, y, w, CHIP_H, CHIP_H / 2, active ? mix(S_BG, S_PRIM, 13) : hot ? S_ACCENT : S_CARD, 255, CORNER_ALL);
    gfx_rrect_ring(x, y, w, CHIP_H, CHIP_H / 2, 1, active ? mix(S_BG, S_PRIM, 45) : S_BORDER, 255);
    gfx_text_aa(x + 15, y + 6, label, active ? S_PRIM : hot ? S_FG : S_MUTED, FACE_BODY); addhit(x, y, w, CHIP_H, kind, arg); return w;
}
static void eyebrow(int x, int y, const char *s) { char u[48]; upper(u, sizeof u, s); gfx_text_aa(x, y, u, S_PRIM, FACE_BODY); }
static void status_line(int x, int y, int w, int i) {                    /* Flatpak / Installed / Working + category at the right */
    int st = host_store_state(i); box_icon(x, y + 4, st == 1 ? T_SUCCESS : S_PRIM);
    gfx_text_aa(x + 18, y, st == 1 ? "Installed" : st == 2 ? "Working..." : "Flatpak", st == 1 ? T_SUCCESS : st == 2 ? S_PRIM : S_MUTED, FACE_BODY);
    char c[40]; ellipsize(c, sizeof c, host_store_category(i), w / 2, FACE_BODY); gfx_text_aa(x + w - gfx_text_width(c, FACE_BODY), y, c, S_MUTED, FACE_BODY);
}
static void app_card(int x, int y, int w, int i) {
    if (y + CARD_H <= NAV_H || y >= ch) return;
    bool hot = in(mx, my, x, y, w, CARD_H) && my > NAV_H;
    gfx_rrect(x, y, w, CARD_H, 16, hot ? mix(S_CARD, 0xFFFFFF, 3) : S_CARD, 255, CORNER_ALL); gfx_rrect_ring(x, y, w, CARD_H, 16, 1, hot ? mix(S_BORDER, S_PRIM, 35) : S_BORDER, 255);
    tile(x + 16, y + 16, 44, i); int tx = x + 16 + 44 + 14, tw = w - (tx - x) - 16; char nm[48]; ellipsize(nm, sizeof nm, host_store_name(i), tw, FACE_BOLD);
    gfx_text_aa(tx, y + 14, nm, S_FG, FACE_BOLD); wrap(tx, y + 36, tw, host_store_desc(i), S_MUTED, 2, 18);
    gfx_rect(x + 16, y + CARD_H - 36, w - 32, 1, S_BORDER); status_line(x + 16, y + CARD_H - 28, w - 32, i); addhit(x, y, w, CARD_H, H_APP, i);
}
static void app_row(int x, int y, int w, int i, bool last) {
    if (y + ROW_H <= NAV_H || y >= ch) return;
    bool hot = in(mx, my, x, y, w, ROW_H) && my > NAV_H; if (hot) gfx_rect(x + 1, y, w - 2, ROW_H, mix(S_CARD, 0xFFFFFF, 3));
    tile(x + 14, y + 5, 44, i); int tx = x + 14 + 44 + 12, rw = w < 560 ? 0 : 230, tw = w - (tx - x) - rw - 16; char t[64];
    ellipsize(t, sizeof t, host_store_name(i), tw, FACE_BOLD); gfx_text_aa(tx, y + 8, t, S_FG, FACE_BOLD); ellipsize(t, sizeof t, host_store_desc(i), tw, FACE_BODY); gfx_text_aa(tx, y + 29, t, S_MUTED, FACE_BODY);
    if (rw) { char sz[24] = ""; if (host_store_size_mb(i) >= 1000) snprintf(sz, sizeof sz, "%.1f GB", host_store_size_mb(i) / 1000.0); else if (host_store_size_mb(i)) snprintf(sz, sizeof sz, "%d MB", host_store_size_mb(i));
        gfx_text_aa(x + w - 44 - gfx_text_width(sz, FACE_BODY), y + 18, sz, S_MUTED, FACE_BODY); ellipsize(t, sizeof t, host_store_category(i), 120, FACE_BODY); gfx_text_aa(x + w - 150 - gfx_text_width(t, FACE_BODY), y + 18, t, S_MUTED, FACE_BODY); }
    gfx_line(x + w - 28, y + 22, x + w - 20, y + 30, hot ? S_PRIM : S_MUTED, 255); gfx_line(x + w - 20, y + 22, x + w - 20, y + 30, hot ? S_PRIM : S_MUTED, 255); gfx_line(x + w - 28, y + 22, x + w - 20, y + 22, hot ? S_PRIM : S_MUTED, 255);
    if (!last) gfx_rect(x + 1, y + ROW_H - 1, w - 2, 1, S_BORDER);
    addhit(x, y, w, ROW_H, H_APP, i);
}
static int cols_for(int w) { return w >= 700 ? 3 : w >= 440 ? 2 : 1; }
static int grid(int x, int y, int w, const int *idx, int n) {            /* app cards in a grid, returns y after the grid */
    int cols = cols_for(w), cwid = (w - GAP * (cols - 1)) / cols;
    for (int k = 0; k < n; k++) app_card(x + (k % cols) * (cwid + GAP), y + (k / cols) * (CARD_H + GAP), cwid, idx[k]);
    return y + ((n + cols - 1) / cols) * (CARD_H + GAP);
}
static int find_id(const char *id) { for (int i = 0; i < host_store_count(); i++) if (!strcmp(host_store_id(i), id)) return i; return -1; }
static int chips_row(int x, int y, int w) {                              /* All apps + one chip per category, wraps to more rows */
    int cx = x, cy = y;
    for (int k = 0; k <= ncats; k++) {
        const char *lb = k == 0 ? "All apps" : cats[k - 1]; int cwd = gfx_text_width(lb, FACE_BODY) + 30;
        if (cx + cwd > x + w && cx > x) { cx = x; cy += CHIP_H + 8; }
        cx += chip(cx, cy, lb, sel_cat == k && view != V_DISCOVER ? true : (view == V_DISCOVER && k == 0), H_CHIP, k) + 8;
    }
    return cy + CHIP_H;
}
static void btn(int x, int y, int w, const char *lb, int style, int kind, int arg) {   /* style 0 = primary, 1 = outline, 2 = danger */
    bool hot = in(mx, my, x, y, w, BTN_H) && my > NAV_H;
    if (style == 0) gfx_rrect(x, y, w, BTN_H, BTN_H / 2, hot ? mix(S_PRIM, 0xFFFFFF, 14) : S_PRIM, 255, CORNER_ALL);
    else { gfx_rrect(x, y, w, BTN_H, BTN_H / 2, hot ? S_ACCENT : S_CARD, 255, CORNER_ALL); gfx_rrect_ring(x, y, w, BTN_H, BTN_H / 2, 1, style == 2 && hot ? T_ERROR : S_BORDER, 255); }
    text_c(x + w / 2, y + 9, lb, style == 0 ? S_ON : style == 2 ? (hot ? T_ERROR : S_MUTED) : S_FG, FACE_BOLD); addhit(x, y, w, BTN_H, kind, arg);
}
static void action_btns(int x, int y, int i) {
    int st = host_store_state(i);
    if (st == 0) btn(x, y, 112, "Install", 0, H_ACT, i);
    else if (st == 1) { btn(x, y, 112, "Open", 0, H_ACT, i); btn(x + 124, y, 112, "Remove", 2, H_REMOVE, i); }
    else { gfx_rrect(x, y, 168, BTN_H, BTN_H / 2, S_CARD, 255, CORNER_ALL); gfx_rrect_ring(x, y, 168, BTN_H, BTN_H / 2, 1, S_BORDER, 255);
        int seg = 40, run = 168 - 36 - seg, off = (int)((phase * 3) % (uint32_t)(2 * run)); if (off > run) off = 2 * run - off;
        gfx_rrect(x + 18, y + BTN_H - 12, 132, 4, 2, S_SEC, 255, CORNER_ALL); gfx_rrect(x + 18 + off, y + BTN_H - 12, seg, 4, 2, S_PRIM, 255, CORNER_ALL); text_c(x + 84, y + 5, "Working...", S_MUTED, FACE_BODY); }
}

/* ---- pages. y = screen y of the next element (already minus scroll); every page returns the screen y of its end ---- */
static int page_discover(int x, int y, int w) {
    int n = host_store_count();
    gfx_rrect(x, y, 330, 26, 13, S_CARD, 255, CORNER_ALL); gfx_rrect_ring(x, y, 330, 26, 13, 1, S_BORDER, 255); box_icon(x + 12, y + 8, S_PRIM);
    gfx_text_aa(x + 32, y + 4, "A curated software collection for SaarOS", S_MUTED, FACE_BODY); y += 44;
    gfx_text_aa(x, y, "Software that", S_FG, FACE_LARGE); y += 34; gfx_text_aa(x, y, "belongs on ", S_FG, FACE_LARGE);
    int ex = x + gfx_text_width("belongs on ", FACE_LARGE); gfx_text_aa(ex, y, "SaarOS", S_PRIM, FACE_LARGE); gfx_text_aa(ex + gfx_text_width("SaarOS", FACE_LARGE), y, ".", S_FG, FACE_LARGE); y += 44;
    y = wrap(x, y, w < 520 ? w : 520, "A curated collection of desktop software, with clear package details, upstream sources and a consistent path to installation.", S_MUTED, 3, 22) + 12;
    char b[40]; int sx = x; snprintf(b, sizeof b, "%d", n); gfx_text_aa(sx, y, b, S_FG, FACE_BOLD); sx += gfx_text_width(b, FACE_BOLD) + 6; gfx_text_aa(sx, y, "apps in the catalogue", S_MUTED, FACE_BODY); sx += gfx_text_width("apps in the catalogue", FACE_BODY) + 16;
    snprintf(b, sizeof b, "%d", ncats); gfx_rect(sx, y + 2, 1, 16, S_BORDER); sx += 16; gfx_text_aa(sx, y, b, S_FG, FACE_BOLD); sx += gfx_text_width(b, FACE_BOLD) + 6; gfx_text_aa(sx, y, "categories", S_MUTED, FACE_BODY); sx += gfx_text_width("categories", FACE_BODY) + 16;
    if (sx + 200 < x + w) { gfx_rect(sx, y + 2, 1, 16, S_BORDER); sx += 16; gfx_text_aa(sx, y, "Curated", S_FG, FACE_BOLD); sx += gfx_text_width("Curated", FACE_BOLD) + 6; gfx_text_aa(sx, y, "by SaarOS maintainers", S_MUTED, FACE_BODY); }
    y += 52;
    /* featured */
    int fi = find_id("org.blender.Blender"); if (fi < 0) fi = 0;
    if (n > 0) {
        int fh = 210, rw = w >= 560 ? w * 36 / 100 : 0; bool hot = in(mx, my, x, y, w, fh) && my > NAV_H;
        gfx_rrect(x, y, w, fh, 22, S_CARD, 255, CORNER_ALL); gfx_rrect_ring(x, y, w, fh, 22, 1, hot ? mix(S_BORDER, S_PRIM, 30) : S_BORDER, 255);
        if (rw) { gfx_rrect_grad(x + w - rw, y + 1, rw - 1, fh - 2, 21, mix(S_CARD, S_PRIM, 10), S_CARD, 255, (CORNER_TR | CORNER_BR));
            int cx = x + w - rw / 2, cy = y + fh / 2; for (int r = 1; r <= 2; r++) { int rr = 28 + r * 28; gfx_rrect_ring(cx - rr, cy - rr, rr * 2, rr * 2, rr, 1, mix(S_CARD, S_PRIM, 14 - r * 3), 255); }
            tile(cx - 36, cy - 36, 72, fi); }
        eyebrow(x + 26, y + 22, "Featured this week"); tile(x + 26, y + 48, 44, fi);
        char t[64]; ellipsize(t, sizeof t, host_store_name(fi), w - rw - 130, FACE_LARGE); gfx_text_aa(x + 82, y + 44, t, S_FG, FACE_LARGE);
        ellipsize(t, sizeof t, host_store_developer(fi)[0] ? host_store_developer(fi) : host_store_category(fi), w - rw - 130, FACE_BODY); gfx_text_aa(x + 82, y + 72, t, S_MUTED, FACE_BODY);
        wrap(x + 26, y + 104, w - rw - 52, host_store_desc(fi), S_MUTED, 2, 20);
        btn(x + 26, y + fh - 54, 112, "View app", 0, H_APP, fi); btn(x + 150, y + fh - 54, 138, "Browse all apps", 1, H_BROWSE, 0);
        y += fh + 44;
    }
    eyebrow(x, y, "Categories"); y += 24; gfx_text_aa(x, y, "Find your corner", S_FG, FACE_LARGE); y += 42; y = chips_row(x, y, w) + 44;
    /* maintainer picks */
    static const char *const pick_ids[6] = { "com.visualstudio.code", "com.obsproject.Studio", "org.blender.Blender", "org.godotengine.Godot", "org.kde.krita", "md.obsidian.Obsidian" };
    int pk[6], np = 0; for (int k = 0; k < 6; k++) { int i = find_id(pick_ids[k]); if (i >= 0) pk[np++] = i; }
    for (int i = 0; i < n && np < 6; i++) { bool dup = false; for (int k = 0; k < np; k++) dup |= pk[k] == i; if (!dup) pk[np++] = i; }
    if (np) {
        eyebrow(x, y, "SaarOS picks"); y += 24; gfx_text_aa(x, y, "Chosen by the maintainers", S_FG, FACE_LARGE);
        gfx_text_aa(x + w - gfx_text_width("All apps", FACE_BODY), y + 8, "All apps", in(mx, my, x + w - 70, y, 70, 28) ? S_PRIM : S_MUTED, FACE_BODY); addhit(x + w - 70, y, 70, 28, H_BROWSE, 0); y += 36;
        y = wrap(x, y, w, "The apps we install first on a fresh system, and keep recommending.", S_MUTED, 1, 20) + 14; y = grid(x, y, w, pk, np) + 28;
    }
    /* list: last five catalogue entries */
    int nn = n < 5 ? n : 5;
    if (nn) {
        eyebrow(x, y, "Just added"); y += 24; gfx_text_aa(x, y, "New in the catalogue", S_FG, FACE_LARGE);
        gfx_text_aa(x + w - gfx_text_width("See everything", FACE_BODY), y + 8, "See everything", in(mx, my, x + w - 110, y, 110, 28) ? S_PRIM : S_MUTED, FACE_BODY); addhit(x + w - 110, y, 110, 28, H_BROWSE, 0); y += 44;
        gfx_rrect(x, y, w, nn * ROW_H, 18, S_CARD, 255, CORNER_ALL); gfx_rrect_ring(x, y, w, nn * ROW_H, 18, 1, S_BORDER, 255);
        for (int k = 0; k < nn; k++) app_row(x, y + k * ROW_H, w, n - 1 - k, k == nn - 1);
        y += nn * ROW_H + 24;
    }
    return y;
}
static int page_head(int x, int y, int w, const char *eb, const char *title, const char *sub) { (void)w;
    eyebrow(x, y, eb); y += 22; gfx_text_aa(x, y, title, S_FG, FACE_LARGE); y += 40; gfx_text_aa(x, y, sub, S_MUTED, FACE_BODY); return y + 30;
}
static int page_list(int x, int y, int w) {
    char sub[48]; snprintf(sub, sizeof sub, "%d app%s in this view.", nvis, nvis == 1 ? "" : "s");
    if (view == V_INSTALLED) y = page_head(x, y, w, "Library", "Installed apps", sub); else y = page_head(x, y, w, "Catalogue", qlen ? "Search results" : "Every app we ship", sub);
    { int wa = gfx_text_width("A-Z", FACE_BODY) + 30, wz = gfx_text_width("Size", FACE_BODY) + 30, sx = x + w - wa - wz - 8;
      if (w >= 460) { gfx_text_aa(sx - 44, y - 30, "Sort", S_MUTED, FACE_BODY); chip(sx, y - 36, "A-Z", sort_mode == 0, H_SORT, 0); chip(sx + wa + 8, y - 36, "Size", sort_mode == 1, H_SORT, 1); } }
    y = chips_row(x, y, w) + 24;
    if (!nvis) {
        const char *a = qlen ? "No apps match your search" : view == V_INSTALLED ? "Nothing installed yet" : "No apps here", *b = qlen ? "Try another word, or press Esc to clear the search." : view == V_INSTALLED ? "Open Browse and choose an app to install." : "Choose another category.";
        gfx_rrect(x, y, w, 120, 18, S_CARD, 255, CORNER_ALL); gfx_rrect_ring(x, y, w, 120, 18, 1, S_BORDER, 255); text_c(x + w / 2, y + 36, a, S_FG, FACE_BOLD); text_c(x + w / 2, y + 66, b, S_MUTED, FACE_BODY); return y + 144;
    }
    return grid(x, y, w, visible_idx, nvis) + 14;
}
static int page_updates(int x, int y, int w) {
    y = page_head(x, y, w, "Maintenance", "Updates", "Keep installed apps current.");
    gfx_rrect(x, y, w, 132, 18, S_CARD, 255, CORNER_ALL); gfx_rrect_ring(x, y, w, 132, 18, 1, S_BORDER, 255);
    text_c(x + w / 2, y + 36, "Update checking is not available yet", S_FG, FACE_BOLD);
    wrap(x + 40, y + 70, w - 80, "Installed apps stay on the version you installed. Remove and install an app again to get the catalogue version.", S_MUTED, 2, 20);
    return y + 156;
}
static void perm_words(const char *flag, const char **text, bool *broad) {
    static const struct { const char *f, *t; bool broad; } map[] = {
        { "--share=network", "Can use the network", false }, { "--filesystem=home", "Can read and write your home folder", true },
        { "--filesystem=host", "Can read and write all files on the system", true }, { "--device=all", "Can use all devices (camera, microphone, USB)", true },
        { "--device=dri", "Graphics acceleration", false }, { "--socket=pulseaudio", "Can play and record sound", false },
        { "--share=ipc", "Shares memory with other apps", false },
    };
    for (unsigned k = 0; k < sizeof map / sizeof map[0]; k++) if (!strcmp(flag, map[k].f)) { *text = map[k].t; *broad = map[k].broad; return; }
    *text = flag; *broad = false;                                       /* unknown flag: show it as listed, never invent a meaning */
}
static int page_detail(int x, int y, int w) {
    int i = detail; char t[200];
    int bw = chip(x, y, "< Back", false, H_BACK, 0); (void)bw; y += CHIP_H + 24;
    tile(x, y, 72, i); int tx = x + 90, tw = w - 90;
    ellipsize(t, sizeof t, host_store_name(i), tw, FACE_LARGE); gfx_text_aa(tx, y + 4, t, S_FG, FACE_LARGE);
    snprintf(t, sizeof t, "%s%s%s", host_store_developer(i)[0] ? host_store_developer(i) : "Developer not listed", host_store_version(i)[0] ? "  -  v" : "", host_store_version(i));
    char e[200]; ellipsize(e, sizeof e, t, tw, FACE_BODY); gfx_text_aa(tx, y + 42, e, S_MUTED, FACE_BODY); y += 72 + 22;
    y = wrap(x, y, w < 620 ? w : 620, host_store_desc(i), S_FG, 3, 22) + 14;
    action_btns(x, y, i); y += BTN_H + 22;
    int cx = x; snprintf(t, sizeof t, "%s", host_store_category(i)); cx += chip(cx, y, t, true, H_CHIP, 0) + 8;
    if (host_store_size_mb(i)) { snprintf(t, sizeof t, "About %d MB", host_store_size_mb(i)); cx += chip(cx, y, t, false, H_CHIP, 0) + 8; }
    snprintf(t, sizeof t, "Licence %s", host_store_license(i)[0] ? host_store_license(i) : "not listed"); chip(cx, y, t, false, H_CHIP, 0); y += CHIP_H + 26;
    const char *pm = host_store_permissions(i); char buf[160]; snprintf(buf, sizeof buf, "%s", pm); int rows = 0; if (pm[0]) { rows = 1; for (const char *c = pm; *c; c++) if (*c == ',') rows++; }
    int ph = 56 + (rows ? rows * 26 : 26) + 36; gfx_rrect(x, y, w, ph, 18, S_CARD, 255, CORNER_ALL); gfx_rrect_ring(x, y, w, ph, 18, 1, S_BORDER, 255);
    gfx_text_aa(x + 20, y + 18, "Permissions", S_FG, FACE_BOLD); int py = y + 52;
    if (!pm[0]) gfx_text_aa(x + 20, py, "No permissions listed in the catalogue.", S_MUTED, FACE_BODY), py += 26;
    else { char *sp = NULL; for (char *f = strtok_r(buf, ",", &sp); f; f = strtok_r(NULL, ",", &sp)) { const char *wd; bool broad; perm_words(f, &wd, &broad);
        gfx_rrect(x + 20, py + 6, 8, 8, 4, broad ? T_WARNING : T_SUCCESS, 255, CORNER_ALL); gfx_text_aa(x + 38, py, wd, broad ? S_FG : S_MUTED, FACE_BODY); py += 26; } }
    gfx_text_aa(x + 20, py + 6, "Permissions come from the catalogue and are not verified yet.", mix(S_MUTED, S_BG, 25), FACE_BODY);
    y += ph + 16;
    if (host_store_homepage(i)[0]) { ellipsize(t, sizeof t, host_store_homepage(i), w, FACE_BODY); gfx_text_aa(x, y, t, S_MUTED, FACE_BODY); y += 30; }
    int more[3], nm = 0; for (int k = 0; k < host_store_count() && nm < 3; k++) if (k != i && !strcmp(host_store_category(k), host_store_category(i))) more[nm++] = k;
    if (nm) { y += 14; char eb[64]; snprintf(eb, sizeof eb, "More in %s", host_store_category(i)); eyebrow(x, y, eb); y += 26; y = grid(x, y, w, more, nm); }
    return y;
}
static void nav_bar(void) {
    gfx_rect(0, 0, cw, NAV_H, S_BG); gfx_rect(0, NAV_H - 1, cw, 1, S_BORDER);
    gfx_rrect_grad(PADX, 13, 30, 30, 9, mix(S_PRIM, 0xFFFFFF, 18), mix(S_PRIM, 0x000000, 35), 255, CORNER_ALL); text_c(PADX + 15, 17, "S", S_ON, FACE_BOLD);
    int x = PADX + 30 + 10; gfx_text_aa(x, 18, "SaarOS", S_FG, FACE_BOLD); x += gfx_text_width("SaarOS", FACE_BOLD); gfx_text_aa(x, 18, " Store", S_MUTED, FACE_BODY); x += gfx_text_width(" Store", FACE_BODY) + 22;
    int ninst = 0; for (int i = 0; i < host_store_count(); i++) if (host_store_state(i) == 1) ninst++;
    for (int k = 0; k < 4; k++) {
        char lb[24]; snprintf(lb, sizeof lb, k == V_INSTALLED && ninst ? "%s  %d" : "%s", view_name[k], ninst);
        int pw = gfx_text_width(lb, FACE_BODY) + 28; bool act = detail < 0 && view == k, hot = in(mx, my, x, 11, pw, 34);
        if (act) gfx_rrect(x, 11, pw, 34, 17, S_CARD, 255, CORNER_ALL); else if (hot) gfx_rrect(x, 11, pw, 34, 17, mix(S_BG, S_CARD, 60), 255, CORNER_ALL);
        text_c(x + pw / 2, 17, lb, act || hot ? S_FG : S_MUTED, FACE_BODY); addhit(x, 11, pw, 34, H_NAV, k); x += pw + 4;
    }
    int av = 32, ax = cw - PADX - av, sw = ax - 12 - (x + 8); if (sw > 270) sw = 270; int sx = ax - 12 - sw;
    if (sw >= 92) {
        gfx_rrect(sx, 11, sw, 34, 17, mix(S_BG, S_CARD, 60), 255, CORNER_ALL); gfx_rrect_ring(sx, 11, sw, 34, 17, 1, qlen ? mix(S_BORDER, S_PRIM, 50) : S_BORDER, 255);
        gfx_rrect_ring(sx + 14, 22, 12, 12, 6, 2, qlen ? S_MUTED : mix(S_MUTED, S_BG, 35), 255); gfx_line(sx + 24, 33, sx + 28, 37, qlen ? S_MUTED : mix(S_MUTED, S_BG, 35), 255);
        if (qlen) { char q[40]; ellipsize(q, sizeof q, query, sw - 56, FACE_BODY); gfx_text_aa(sx + 36, 17, q, S_FG, FACE_BODY); if ((phase / 30) % 2 == 0) gfx_rect(sx + 38 + gfx_text_width(q, FACE_BODY), 17, 2, 18, S_PRIM); }
        else gfx_text_aa(sx + 36, 17, sw > 190 ? "Search the catalogue" : "Search", mix(S_MUTED, S_BG, 25), FACE_BODY);
        addhit(sx, 11, sw, 34, H_SEARCH, 0);
    }
    gfx_rrect(ax, 12, av, av, av / 2, mix(S_BG, S_PRIM, 15), 255, CORNER_ALL); gfx_rrect_ring(ax, 12, av, av, av / 2, 1, mix(S_BG, S_PRIM, 30), 255); text_c(ax + av / 2, 18, "S", S_PRIM, FACE_BOLD);
}
static void draw(void) {
    uint32_t *cv = gui_ext_canvas(slot, &cw, &ch); if (!cv) return;
    gfx_target(cv, (uint32_t)cw, (uint32_t)ch); nhit = 0;
    for (int i = 0; i < cw * ch; i++) cv[i] = S_BG;
    int w = cw - 2 * PADX; if (w > MAXW) w = MAXW; int x = (cw - w) / 2, top = NAV_H - scroll;
    if (view == V_DISCOVER && detail < 0) gfx_rrect_grad(0, top, cw, 280, 0, mix(S_BG, S_PRIM, 8), S_BG, 255, CORNER_ALL);   /* warm glow behind the hero */
    int y = top + 34, end;
    if (detail >= 0) end = page_detail(x, y, w);
    else if (view == V_DISCOVER) end = page_discover(x, y, w);
    else if (view == V_UPDATES) end = page_updates(x, y, w);
    else end = page_list(x, y, w);
    end += 14; gfx_rect(x, end, w, 1, S_BORDER); gfx_text_aa(x, end + 14, "SaarOS Store - curated by the SaarOS maintainers", mix(S_MUTED, S_BG, 25), FACE_BODY);
    gfx_text_aa(x + w - gfx_text_width("Flatpak ready", FACE_BODY), end + 14, "Flatpak ready", mix(S_MUTED, S_BG, 25), FACE_BODY);
    content_h = end + 56 - top;                                        /* total page height, independent of scroll */
    if (content_h > ch - NAV_H) { int vh = ch - NAV_H, th = vh * vh / content_h; if (th < 28) th = 28; int m = content_h - vh; int ty = NAV_H + (m ? (vh - th) * scroll / m : 0); gfx_rrect(cw - 8, ty, 4, th, 2, S_BORDER, 255, CORNER_ALL); }
    int nh0 = nhit; nav_bar();
    if (nh0 < nhit) { static typeof(hit[0]) tmp[MAXHIT]; memcpy(tmp, hit + nh0, (size_t)(nhit - nh0) * sizeof hit[0]); memmove(hit + (nhit - nh0), hit, (size_t)nh0 * sizeof hit[0]); memcpy(hit, tmp, (size_t)(nhit - nh0) * sizeof hit[0]); }   /* Tab order: top bar first */
    if (fk >= 0) for (int k = 0; k < nhit; k++) if (hit[k].kind == fk && hit[k].arg == fa && (hit[k].y >= NAV_H || fk == H_NAV || fk == H_SEARCH)) { gfx_rrect_ring(hit[k].x - 2, hit[k].y - 2, hit[k].w + 4, hit[k].h + 4, 14, 2, RGB(0xE6, 0xAE, 0x6B), 255); break; }
    gfx_target(NULL, 0, 0); gui_ext_dirty();
}
static void go_view(int v) { view = v; detail = -1; scroll = 0; if (v != V_BROWSE && v != V_INSTALLED) { sel_cat = 0; } refilter(); }
static void do_action(int kind, int a) {
        switch (kind) {
        case H_NAV: go_view(a); qlen = 0; query[0] = 0; refilter(); break;
        case H_APP: detail = a; scroll = 0; break;
        case H_CHIP: if (detail >= 0) break; if (view == V_DISCOVER) view = V_BROWSE; sel_cat = a; scroll = 0; refilter(); break;
        case H_BACK: detail = -1; scroll = 0; refilter(); break;
        case H_ACT: host_store_action(a); break;
        case H_REMOVE: host_store_remove(a); break;
        case H_BROWSE: go_view(V_BROWSE); break;
        case H_SEARCH: if (view != V_BROWSE) go_view(V_BROWSE); break;
        case H_SORT: sort_mode = a; refilter(); break;
        }
}
static void click_hit(void) {
    fk = -1;
    for (int k = nhit - 1; k >= 0; k--) {
        if (!in(mx, my, hit[k].x, hit[k].y, hit[k].w, hit[k].h)) continue;
        if (my < NAV_H && hit[k].kind != H_NAV && hit[k].kind != H_SEARCH) continue;      /* content scrolled under the bar */
        do_action(hit[k].kind, hit[k].arg); return;
    }
}
static void focus_next(void) {                                          /* Tab: next visible control, scrolled into view */
    int cur = -1; for (int k = 0; k < nhit; k++) if (hit[k].kind == fk && hit[k].arg == fa) { cur = k; break; }
    for (int n = 1; n <= nhit; n++) { int k = (cur + n) % nhit; if (hit[k].kind == H_SEARCH || (hit[k].y < NAV_H && hit[k].kind != H_NAV)) continue;
        fk = hit[k].kind; fa = hit[k].arg; if (hit[k].y + hit[k].h > ch - 8) scroll += hit[k].y + hit[k].h - (ch - 8); return; }
    fk = -1;
}

void store_ui_open(void) {
    if (slot >= 0 && gui_ext_canvas(slot, NULL, NULL)) return;           /* already open: the window manager keeps it */
    int w = 900, h = 620; if (w > gui_ext_max_w()) w = gui_ext_max_w(); if (h > gui_ext_max_h()) h = gui_ext_max_h();
    slot = gui_ext_open("store", "App Store", w, h); if (slot < 0) return;
    build_cats(); detail = -1; view = V_DISCOVER; sel_cat = 0; query[0] = 0; qlen = 0; scroll = 0; content_h = 0;
    { const char *q = getenv("SAAROS_STORE_QUERY"); if (q) { snprintf(query, sizeof query, "%s", q); qlen = (int)strlen(query); view = V_BROWSE; } }   /* test hook */
    { const char *v = getenv("SAAROS_STORE_VIEW"); if (v && atoi(v) >= 0 && atoi(v) < 4) view = atoi(v); }                                            /* test hook: 0 Discover 1 Browse 2 Installed 3 Updates */
    { const char *c = getenv("SAAROS_STORE_CAT"); if (c && atoi(c) >= 0 && atoi(c) <= ncats) { sel_cat = atoi(c); if (view == V_DISCOVER) view = V_BROWSE; } }   /* test hook: category chip */
    { const char *s = getenv("SAAROS_STORE_SCROLL"); if (s) scroll = atoi(s); }                                                                         /* test hook */
    { const char *d = getenv("SAAROS_STORE_DETAIL"); if (d && atoi(d) >= 0 && atoi(d) < host_store_count()) detail = atoi(d); }   /* test hook: open this app's detail page */
    refilter(); last_sig = -1; draw(); clamp_scroll(); draw();
}
static int signature(void) {                                            /* redraw only when something visible changed */
    unsigned s = (fk + 2) * 1009 + (unsigned)fa * 53 + sort_mode * 211 + view * 131 + sel_cat * 17 + qlen * 7 + scroll * 3 + mx * 11 + my * 13 + (detail + 1) * 977;
    for (int i = 0; i < host_store_count(); i++) s = s * 31u + (unsigned)host_store_state(i);
    return (int)s;
}
void store_ui_pump(void) {
    if (slot < 0) return;
    if (!gui_ext_canvas(slot, NULL, NULL)) { slot = -1; return; }
    gui_event_t e; bool changed = false; phase++;
    while (gui_ext_event(slot, &e)) {
        switch (e.type) {
        case EV_CLOSE: gui_ext_close(slot); slot = -1; return;
        case EV_MOUSE_MOVE: mx = e.a; my = e.b; break;
        case EV_MOUSE_DOWN: mx = e.a; my = e.b; click_hit(); changed = true; draw(); break;     /* redraw now so the next event in this batch sees fresh hit areas */
        case EV_KEY: {
            int c = e.a;
            if (c == 9) focus_next();
            else if (fk >= 0 && (c == 10 || c == 13 || c == 32)) { int k0 = fk, a0 = fa; fk = -1; do_action(k0, a0); }
            else if (c == KEY_UP) scroll -= 48; else if (c == KEY_DOWN) scroll += 48;
            else if (c == 27) { fk = -1; if (detail >= 0) detail = -1; else { qlen = 0; query[0] = 0; } refilter(); }
            else if (c == '\b' || c == 127) { if (qlen) { query[--qlen] = 0; refilter(); } else if (detail >= 0) detail = -1; }
            else if (c >= 32 && c < 127 && qlen < 30) { fk = -1; query[qlen++] = (char)c; query[qlen] = 0; if (view != V_INSTALLED) view = V_BROWSE; detail = -1; if (qlen == 1) scroll = 0; refilter(); }
            changed = true; break; }
        default: break;
        }
    }
    refilter(); clamp_scroll();
    int sg = signature(); bool anim = false; for (int i = 0; i < host_store_count(); i++) if (host_store_state(i) == 2) anim = true;
    if (changed || sg != last_sig || anim || (qlen && phase % 30 == 0)) { last_sig = sg; draw(); }
}
