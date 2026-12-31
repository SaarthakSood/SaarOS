/* Touchpad engine (no Linux headers, so it can be unit-tested): turns finger positions into pointer motion, tap-to-click,
 * two-finger tap = right click and two-finger drag = scroll. Works with multi-touch slots (ABS_MT_*) or, on old pads, with the
 * single ABS_X/ABS_Y + BTN_TOOL_* finger-count events. Feed events with tpad_*(), call tpad_sync() at every SYN_REPORT. */
#ifndef TPAD_H
#define TPAD_H
#include <string.h>
#define TP_SLOTS 10
typedef struct {
    int rx, ry;                         /* axis ranges (max - min); must be > 0 */
    int has_mt;
    int slot; struct { int valid, x, y; } s[TP_SLOTS];
    int btn_n; int lx, ly;              /* legacy: finger count from BTN_TOOL_*, last ABS_X/ABS_Y */
    int prev_n, maxn, have_prev, px, py, moved; long long tdown;
    int sw;                             /* screen width in pixels: full pad width = 1.5 screens */
    long long out_dx, out_dy; int out_scroll; int out_click;   /* results, read and cleared by tpad_take() */
    long long scroll_acc;
    int lastx, lasty;                   /* last centroid, for the clickpad right-click zone */
} tpad_t;
static inline void tpad_init(tpad_t *t, int rx, int ry, int has_mt, int screen_w) { memset(t, 0, sizeof *t); t->rx = rx > 0 ? rx : 1; t->ry = ry > 0 ? ry : 1; t->has_mt = has_mt; t->sw = screen_w; }
static inline void tpad_set_screen(tpad_t *t, int w) { t->sw = w; }
/* BTN_TOOL_FINGER/DOUBLETAP/TRIPLETAP: n = 1/2/3, val = 0/1 */
static inline void tpad_tool(tpad_t *t, int n, int val) { if (val) { if (n > t->btn_n) t->btn_n = n; } else if (n >= t->btn_n) t->btn_n = n - 1; }
static inline void tpad_abs_xy(tpad_t *t, int is_y, int v) { if (is_y) t->ly = v; else t->lx = v; }
static inline void tpad_mt_slot(tpad_t *t, int v) { t->slot = v < 0 ? 0 : v >= TP_SLOTS ? TP_SLOTS - 1 : v; }
static inline void tpad_mt_id(tpad_t *t, int v) { t->s[t->slot].valid = v >= 0; }
static inline void tpad_mt_xy(tpad_t *t, int is_y, int v) { if (is_y) t->s[t->slot].y = v; else t->s[t->slot].x = v; }
static inline int tpad_abs(int v) { return v < 0 ? -v : v; }
static inline void tpad_sync(tpad_t *t, long long ms) {
    int n = 0, cx = t->lx, cy = t->ly;
    if (t->has_mt) {
        long sx = 0, sy = 0;
        for (int i = 0; i < TP_SLOTS; i++) if (t->s[i].valid) { n++; sx += t->s[i].x; sy += t->s[i].y; }
        if (n) { cx = (int)(sx / n); cy = (int)(sy / n); }
    } else n = t->btn_n;
    if (n > 3) n = 3;
    if (n) { t->lastx = cx; t->lasty = cy; }
    if (n != t->prev_n) {
        if (t->prev_n == 0 && n > 0) { t->tdown = ms; t->moved = 0; t->maxn = n; }
        else if (n > t->maxn) t->maxn = n;
        if (n == 0 && t->prev_n > 0) {                                  /* all fingers up: was it a tap? */
            if (ms - t->tdown < 250 && t->moved < t->rx / 25) { if (t->maxn == 1) t->out_click |= 1; else if (t->maxn == 2) t->out_click |= 2; }
        }
        t->have_prev = 0; t->scroll_acc = 0;
        t->prev_n = n;
    }
    if (n > 0) {
        if (t->have_prev) {
            int dx = cx - t->px, dy = cy - t->py;
            if (tpad_abs(dx) > t->rx / 4 || tpad_abs(dy) > t->ry / 4) { dx = dy = 0; }      /* a jump (finger swap, palm): not motion */
            t->moved += tpad_abs(dx) + tpad_abs(dy);
            if (n == 1) { t->out_dx += (long long)dx * t->sw * 3 / 2 / t->rx; t->out_dy += (long long)dy * t->sw * 3 / 2 / t->rx; }
            else if (n == 2) {
                t->scroll_acc += dy;
                long step = t->ry / 18 ? t->ry / 18 : 1;                  /* ~18 steps over the pad height */
                while (t->scroll_acc >= step) { t->out_scroll++; t->scroll_acc -= step; }
                while (t->scroll_acc <= -step) { t->out_scroll--; t->scroll_acc += step; }
            }
        }
        t->px = cx; t->py = cy; t->have_prev = 1;
    }
}
/* physical clickpad press: returns 2 (right) when the finger is in the bottom-right corner, else 1 (left); 2 fingers down = right */
static inline int tpad_press_button(const tpad_t *t) {
    if (t->prev_n >= 2) return 2;
    return (t->prev_n == 1 && t->lastx > t->rx * 6 / 10 && t->lasty > t->ry * 7 / 10) ? 2 : 1;
}
static inline void tpad_take(tpad_t *t, long long *dx, long long *dy, int *scroll, int *click) { *dx = t->out_dx; *dy = t->out_dy; *scroll = t->out_scroll; *click = t->out_click; t->out_dx = t->out_dy = 0; t->out_scroll = 0; t->out_click = 0; }
#endif
