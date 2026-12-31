#pragma once
/* SaarOS shared UI kit for first-party apps (Files, Settings, ...). Window chrome (title bar, close, snap) is drawn by the
 * compositor, so every app already shares one frame; this header gives the CONTENT the same vocabulary:
 * tokens (include/theme.h), buttons, cards, sidebar items, status bar, gauges, scrollbars, empty/error states,
 * dialogs, context menus and formatting helpers. New apps should build on this instead of inventing a look. */
#define SAAR_USE_LIBC
#include "lib.h"
#define SAAR_USER_THEME
static inline unsigned ui_tok(int tk);
#include "theme.h"

/* ---- theme tokens: follow the wallpaper + harmony mode (theme engine). Cached, re-validated against the palette generation every 64 lookups, so a wallpaper/mode change shows on the next repaint ---- */
static inline unsigned ui_tok(int tk) {
    static unsigned v[16], have, gen, calls;
    if ((calls++ & 63) == 0) { unsigned g = (unsigned)hw_control(HW_ACCENT, 14); if (g != gen) { gen = g; have = 0; } }
    if (!(have & (1u << tk))) { v[tk] = (unsigned)hw_control(HW_ACCENT, tk) & 0xFFFFFFu; have |= 1u << tk; }
    return v[tk];
}
static inline unsigned ui_brand(int which) { return ui_tok(which); }
#define UI_ACC   ui_tok(0)
#define UI_ON    ui_tok(1)
#define UI_ACC2  ui_tok(2)
#define UI_COMP  ui_tok(3)   /* harmony partner (complementary / analogous / triadic) */
#define UI_COMP2 ui_tok(4)

typedef struct { int x, y, w, h; } ui_rect_t;
static inline int ui_in(ui_rect_t r, int px, int py) { return px >= r.x && px < r.x + r.w && py >= r.y && py < r.y + r.h; }
static inline unsigned ui_mix(unsigned a, unsigned b, int t) {          /* t 0..255 : a -> b */
    unsigned r = (((a >> 16) & 255) * (unsigned)(255 - t) + ((b >> 16) & 255) * (unsigned)t) / 255;
    unsigned g = (((a >> 8) & 255) * (unsigned)(255 - t) + ((b >> 8) & 255) * (unsigned)t) / 255;
    unsigned bl = ((a & 255) * (unsigned)(255 - t) + (b & 255) * (unsigned)t) / 255;
    return (r << 16) | (g << 8) | bl;
}

#define KEY_LEFT 0x80
#define KEY_RIGHT 0x81
#define KEY_UP 0x82
#define KEY_DOWN 0x83

/* ---- text ---- */
static inline void ui_ellipsize(char *dst, int cap, const char *src, int maxw, int face) {
    int n = 0; while (src[n] && n < cap - 4) { dst[n] = src[n]; n++; } dst[n] = 0;
    if (text_width(dst, face) <= maxw) return;
    while (n > 1) { dst[n - 1] = 0; n--; if (text_width(dst, face) + text_width("...", face) <= maxw) break; }
    dst[n] = '.'; dst[n + 1] = '.'; dst[n + 2] = '.'; dst[n + 3] = 0;
}
static inline void ui_text_c(ui_rect_t r, const char *s, unsigned col, int face) {       /* centred in a rect */
    draw_text(r.x + (r.w - text_width(s, face)) / 2, r.y + (r.h - 18) / 2, s, col, face);
}
static inline void ui_size(char *b, unsigned long n) {
    if (n < 1024) { snprintf(b, 24, "%lu B", n); return; }
    if (n < 1024 * 1024) { snprintf(b, 24, "%lu.%lu KiB", n / 1024, n % 1024 * 10 / 1024); return; }
    snprintf(b, 24, "%lu.%lu MiB", n / (1024 * 1024), n % (1024 * 1024) * 10 / (1024 * 1024));
}
static inline void ui_kib(char *b, unsigned kib) { ui_size(b, (unsigned long)kib * 1024ul); }

/* ---- controls ---- */
enum { UI_BTN = 0, UI_BTN_PRIMARY, UI_BTN_DANGER, UI_BTN_GHOST };
static inline void ui_button(ui_rect_t r, const char *label, int style, int hot, int enabled) {
    unsigned bg = style == UI_BTN_PRIMARY ? UI_ACC : style == UI_BTN_DANGER ? T_ERROR : style == UI_BTN_GHOST ? T_SURFACE : T_TILE;
    if (hot && enabled) bg = style == UI_BTN ? T_TILE_HOV : style == UI_BTN_GHOST ? T_TILE : ui_mix(bg, 0xFFFFFF, 40);
    unsigned fg = style == UI_BTN_PRIMARY ? UI_ON : style == UI_BTN_DANGER ? (T_IS_LIGHT ? RGB(0xFF, 0xFF, 0xFF) : RGB(0x14, 0x14, 0x1A)) : T_TEXT;
    if (!enabled) { bg = T_SURFACE2; fg = T_FAINT; }
    fill_round(r.x, r.y, r.w, r.h, T_R_CTRL, bg);
    ui_text_c(r, label, fg, FACE_BOLD);
}
static inline void ui_card(ui_rect_t r) { fill_round(r.x, r.y, r.w, r.h, T_R_CARD, T_BORDER); fill_round(r.x + 1, r.y + 1, r.w - 2, r.h - 2, T_R_CARD - 1, T_SURFACE2); }   /* 1 px hairline keeps white cards readable in Light */
static inline void ui_gauge(int x, int y, int w, int pct, unsigned col) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    fill_round(x, y, w, 8, 4, T_TILE);
    if (pct) fill_round(x, y, w * pct / 100 < 8 ? 8 : w * pct / 100, 8, 4, col);
}
static inline void ui_sidebar_item(ui_rect_t r, const char *label, int selected, int hot, int badge) {
    if (selected) { fill_round(r.x, r.y, r.w, r.h, T_R_CTRL, ui_mix(T_SURFACE, UI_ACC, 70)); fill_round(r.x, r.y + 7, 3, r.h - 14, 1, UI_ACC2); }
    else if (hot) fill_round(r.x, r.y, r.w, r.h, T_R_CTRL, T_SURFACE2);
    draw_text(r.x + 14, r.y + (r.h - 18) / 2, label, selected ? T_TEXT : T_MUTED, selected ? FACE_BOLD : FACE_BODY);
    if (badge > 0) { char b[8]; snprintf(b, 8, "%d", badge); int w = text_width(b, FACE_BODY) + 12; fill_round(r.x + r.w - w - 8, r.y + 7, w, 18, 9, UI_ACC); draw_text(r.x + r.w - w - 2, r.y + 7, b, UI_ON, FACE_BODY); }
}
static inline void ui_sidebar_item_icon(ui_rect_t r, const char *label, int selected, int hot, const unsigned *icon) {   /* 20x20 ARGB icon, text shifted right */
    if (selected) { fill_round(r.x, r.y, r.w, r.h, T_R_CTRL, ui_mix(T_SURFACE, UI_ACC, 70)); fill_round(r.x, r.y + 7, 3, r.h - 14, 1, UI_ACC2); }
    else if (hot) fill_round(r.x, r.y, r.w, r.h, T_R_CTRL, T_SURFACE2);
    if (T_IS_LIGHT) {                                                  /* near-white icon pixels would vanish on a light sidebar */
        unsigned px[400], ink = T_MUTED & 0xFFFFFF;
        for (int i = 0; i < 400; i++) { unsigned c = icon[i]; px[i] = ((c >> 16) & 255) > 224 && ((c >> 8) & 255) > 224 && (c & 255) > 224 ? (c & 0xFF000000u) | ink : c; }
        blit_argb(r.x + 10, r.y + (r.h - 20) / 2, 20, 20, px);
    } else blit_argb(r.x + 10, r.y + (r.h - 20) / 2, 20, 20, icon);
    draw_text(r.x + 38, r.y + (r.h - 18) / 2, label, selected ? T_TEXT : T_MUTED, selected ? FACE_BOLD : FACE_BODY);
}
static inline void ui_scrollbar(int x, int y, int h, int total, int visible, int offset) {
    if (total <= visible) return;
    fill_round(x, y, 5, h, 2, T_SURFACE2);
    int th = h * visible / total; if (th < 16) th = 16;
    int ty = y + (h - th) * offset / (total - visible);
    fill_round(x, ty, 5, th, 2, T_FAINT);
}
static inline void ui_status_bar(int x, int y, int w, const char *left, const char *right, unsigned rcol) {
    fill_rect(x, y, w, 1, T_BORDER);
    draw_text(x + 12, y + 6, left, T_MUTED, FACE_BODY);
    if (right) draw_text(x + w - 12 - text_width(right, FACE_BODY), y + 6, right, rcol, FACE_BODY);
}

/* ---- empty / error / loading states: icon disc + title + one line of help ---- */
static inline void ui_state(ui_rect_t area, const char *title, const char *sub, unsigned tone) {
    int cx = area.x + area.w / 2, cy = area.y + area.h / 2 - 40;
    fill_round(cx - 28, cy - 28, 56, 56, 28, T_TILE);
    fill_round(cx - 10, cy - 10, 20, 20, 10, tone);
    fill_round(cx - 4, cy - 4, 8, 8, 4, T_SURFACE);
    draw_text(cx - text_width(title, FACE_BOLD) / 2, cy + 40, title, T_TEXT, FACE_BOLD);
    draw_text(cx - text_width(sub, FACE_BODY) / 2, cy + 62, sub, T_MUTED, FACE_BODY);
}

/* ---- modal dialog: message + up to 2 buttons (+ optional single-line text field). Caller keeps the returned rects for hit-testing. ---- */
typedef struct { ui_rect_t box, ok, cancel, field; } ui_dialog_t;
static inline ui_dialog_t ui_dialog(int W, int H, const char *title, const char *l1, const char *l2, const char *field_text, const char *ok, const char *cancel, int danger) {
    ui_dialog_t d; int bw = 340, bh = field_text ? 190 : 156;
    d.box = (ui_rect_t){ (W - bw) / 2, (H - bh) / 2 - 10, bw, bh };
    fill_round(d.box.x - 2, d.box.y - 2, bw + 4, bh + 4, 16, UI_ACC);
    fill_round(d.box.x, d.box.y, bw, bh, 14, T_SURFACE2);
    draw_text(d.box.x + 20, d.box.y + 16, title, T_TEXT, FACE_BOLD);
    if (l1) draw_text(d.box.x + 20, d.box.y + 44, l1, T_MUTED, FACE_BODY);
    if (l2) draw_text(d.box.x + 20, d.box.y + 64, l2, T_MUTED, FACE_BODY);
    d.field = (ui_rect_t){ 0, 0, 0, 0 };
    if (field_text) {
        d.field = (ui_rect_t){ d.box.x + 20, d.box.y + 72, bw - 40, 36 };
        fill_round(d.field.x, d.field.y, d.field.w, d.field.h, T_R_CTRL, T_PAPER);
        draw_text(d.field.x + 12, d.field.y + 9, field_text, T_TEXT, FACE_BODY);
        int cx = d.field.x + 12 + text_width(field_text, FACE_BODY);
        if ((ticks() / 50) & 1) fill_rect(cx + 1, d.field.y + 9, 2, 18, UI_ACC2);
    }
    int by = d.box.y + bh - 52;
    d.ok = (ui_rect_t){ d.box.x + bw - 20 - 110, by, 110, 36 };
    d.cancel = (ui_rect_t){ d.box.x + bw - 20 - 110 - 8 - 90, by, 90, 36 };
    if (!cancel) d.cancel = (ui_rect_t){ -1, -1, 0, 0 };
    ui_button(d.ok, ok, danger ? UI_BTN_DANGER : UI_BTN_PRIMARY, 0, 1);
    if (cancel) ui_button(d.cancel, cancel, UI_BTN, 0, 1);
    return d;
}

/* ---- context menu ---- */
#define UI_MENU_ROW 30
typedef struct { const char *label; int id; int enabled; } ui_item_t;
static inline ui_rect_t ui_menu_rect(int x, int y, int n, int W, int H) {
    ui_rect_t r = { x, y, 190, n * UI_MENU_ROW + 12 };
    if (r.x + r.w > W - 4) r.x = W - 4 - r.w;
    if (r.y + r.h > H - 4) r.y = H - 4 - r.h;
    return r;
}
static inline void ui_menu_draw(ui_rect_t r, const ui_item_t *it, int n, int sel) {
    fill_round(r.x - 1, r.y - 1, r.w + 2, r.h + 2, 12, T_BORDER);
    fill_round(r.x, r.y, r.w, r.h, 11, T_SURFACE2);
    for (int i = 0; i < n; i++) {
        int y = r.y + 6 + i * UI_MENU_ROW;
        if (i == sel && it[i].enabled) fill_round(r.x + 5, y, r.w - 10, UI_MENU_ROW - 2, 8, ui_mix(T_SURFACE2, UI_ACC, 120));
        draw_text(r.x + 16, y + 5, it[i].label, !it[i].enabled ? T_FAINT : i == sel ? T_TEXT : T_MUTED, i == sel ? FACE_BOLD : FACE_BODY);
    }
}
static inline int ui_menu_hit(ui_rect_t r, int n, int px, int py) {
    if (!ui_in(r, px, py)) return -1;
    int i = (py - r.y - 6) / UI_MENU_ROW;
    return i >= 0 && i < n ? i : -1;
}

/* ---- kernel services seen from user mode (SYS_NOTIFY / SYS_TRASH / SYS_FSOP / SYS_SVC / SYS_LAUNCH / SYS_ARG) ---- */
enum { SYS_TRASH_ = 25, SYS_FSOP_ = 26, SYS_SVC_ = 27, SYS_NOTIFY_ = 28, SYS_LAUNCH_ = 29, SYS_ARG_ = 30 };
typedef struct { char name[32]; unsigned size, when, id; } ui_trash_t;
typedef struct { int state, devices; char name[48], reason[80]; } ui_svc_t;
typedef struct { int y, mo, d, h, m, s, wd, fmt24, tz_min, persisted; } ui_clock_t;
typedef struct { int w, h, bpp, scale_pct; char brightness, refresh; char adapter[48]; } ui_display_t;
typedef struct { char name[32], kind[16]; unsigned total_kib, used_kib; char present, mounted, formatted, is_volatile; } ui_storage_t;
typedef struct { char app[16], title[40], body[80]; unsigned when, tick, seq; char read; } ui_notif_t;
static inline int sys_trash(int op, long a, void *b) { return (int)syscall3(SYS_TRASH_, op, a, (long)b); }
static inline int sys_fsop(int op, const char *a, const char *b) { return (int)syscall3(SYS_FSOP_, op, (long)a, (long)b); }
typedef struct { char dev[16]; char label[32]; char fstype[16]; unsigned size_mib; int mounted; } ui_rodisk_t;   /* = svc_rodisk_t */
static inline int sys_svc(int kind, long arg, void *buf) { return (int)syscall3(SYS_SVC_, kind, arg, (long)buf); }
static inline int sys_notify_post(const char *title, const char *body) { return (int)syscall3(SYS_NOTIFY_, 0, (long)title, (long)body); }
static inline int sys_notify(int op, long a, void *b) { return (int)syscall3(SYS_NOTIFY_, op, a, (long)b); }
static inline int sys_launch(const char *app, const char *arg) { return (int)syscall3(SYS_LAUNCH_, (long)app, (long)arg, 0); }
static inline int sys_arg(char *buf32) { return (int)syscall3(SYS_ARG_, (long)buf32, 0, 0); }
static inline void ui_when(char *b, unsigned w) {
    static const char *const M[] = { "?", "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    if (!w) { snprintf(b, 24, "unknown"); return; }
    unsigned mo = (w >> 16) & 15; if (mo > 12) mo = 0;
    snprintf(b, 24, "%u %s %02u:%02u", (w >> 11) & 31, M[mo], (w >> 6) & 31, w & 63);
}
