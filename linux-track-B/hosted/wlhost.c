/* SaarOS hosted: embedded Wayland compositor (Track B). Linux Wayland apps (LibreOffice, GTK/Qt/SDL programs...) open as normal SaarOS
 * windows: same title bar, dock entry, focus, snapping, virtual desktops. No separate display server, no kiosk hand-off.
 *   protocols : wl_compositor, wl_subcompositor, wl_shm (ARGB8888/XRGB8888), xdg_wm_base (toplevels + popups), xdg-decoration (server side: GTK drops its own
 *               title bar), wl_seat (pointer + keyboard), wl_output, wl_data_device_manager (clipboard between Wayland apps)
 *   rendering : every commit is copied (damage rectangle only) into the window canvas of an app slot (gui_ext_* in gui.c); popups (menus,
 *               combo lists) are composited INSIDE their parent's window, so they cannot leave the window
 *   input     : the desktop's events (pointer, typed characters, close) are translated to Wayland events; keymap = US (xkbcommon)
 * Limits: subsurfaces apply immediately and take no input, no GPU buffers (wl_shm only: clients fall back to software rendering), no touch, keys that the desktop does not
 * report (Home/End/PgUp/PgDn/F-keys) never reach the client, wheel arrives as Up/Down keys, US keymap only.
 * Compiled with -DHAVE_WL only; without it this file is empty stubs (wlhost_pump does nothing, wlhost_launch fails). */
#define _GNU_SOURCE
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <errno.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/prctl.h>

unsigned wl_test_up_ms;                     /* test aid: set when the first Wayland window is mapped (read by hostin.c) */
int  wlhost_pump(void);
int  wlhost_launch(const char *what);
int  wlhost_active(void);

#ifndef HAVE_WL
int wlhost_built(void) { return 0; }
int wlhost_pump(void) { return 0; }
int wlhost_launch(const char *what) { (void)what; return -1; }
int wlhost_active(void) { return 0; }
#else
#include <wayland-server.h>
int wlhost_built(void) { return 1; }
#include <xkbcommon/xkbcommon.h>
#include "xdg-shell-server-protocol.h"
#include "xdg-decoration-unstable-v1-server-protocol.h"

/* ---- desktop side (gui.c / host.c); declared here because kernel.h cannot be mixed with these headers ---- */
typedef struct { int type, a, b, c; } gev_t;
enum { E_KEY = 1, E_DOWN = 2, E_UP = 3, E_CLOSE = 4, E_MOVE = 5, E_RIGHT = 6 };
int  gui_ext_open(const char *name, const char *title, int w, int h);
_Bool gui_ext_resize(int s, int w, int h);
uint32_t *gui_ext_canvas(int s, int *w, int *h);
void gui_ext_title(int s, const char *t);
_Bool gui_ext_event(int s, gev_t *e);
_Bool gui_ext_focused(int s);
void gui_ext_dirty(void);
_Bool gui_ext_wanted(int s, int *w, int *h);
void gui_ext_close(int s);
int  gui_ext_max_w(void);
int  gui_ext_max_h(void);
_Bool gui_active(void);
void notify_post(const char *app, const char *title, const char *body);

#define MAXS 64
#define BG 0x1B1C23u                         /* behind translucent pixels */
#define BTN_LEFT_ 0x110
#define BTN_RIGHT_ 0x111

typedef struct pool { struct wl_resource *res; int fd; void *data; size_t size; int refs; } pool_t;
typedef struct buf { struct wl_resource *res; pool_t *pool; int32_t off, w, h, stride; uint32_t fmt; } buf_t;
typedef struct fcb { struct wl_list link; struct wl_resource *res; int queued; } fcb_t;
typedef struct surf surf_t;
struct surf {
    struct wl_resource *res, *xres, *tres, *pres, *dres;
    struct wl_client *cl;
    buf_t *pend; int attached;                       /* attach() seen since the last commit (pend may be NULL = unmap) */
    int dx0, dy0, dx1, dy1, dmg;                     /* accumulated damage (buffer coordinates) */
    struct wl_list fcbs;
    int role;                                        /* 0 none, 1 toplevel, 2 popup, 3 subsurface */
    struct wl_resource *sub; int z;                  /* subsurface: its wl_subsurface object and stacking order among siblings */
    int slot, mapped, bw, bh;
    int geo, gx, gy, gw, gh;                         /* window geometry (crop) */
    uint32_t *base; int basew, baseh;                /* toplevel: last frame at canvas size; popup: its own pixels (bw x bh) */
    int configured, clamp_sent, active;
    uint32_t serial; int popup_grab;
    surf_t *parent; int px, py;                      /* popup: position inside the parent's canvas */
    char title[64], appid[64];
    int close_req; uint64_t close_ms;
    uint64_t last_frame;
    int maxw, maxh, minw, minh;
};
static surf_t *S[MAXS];

typedef struct { int w, h, ax, ay, aw, ah; uint32_t anchor, gravity; int ox, oy; } pos_t;

static struct wl_display *dpy; static struct wl_event_loop *loop;
static int inited, failed; static char sockname[64];
static struct xkb_context *xctx; static struct xkb_keymap *xmap;
static int kc_home, kc_end, kc_pgup, kc_pgdn, kc_fn[12];
static int kc_of[128], sh_of[128], kc_ret, kc_bks, kc_tab, kc_esc, kc_left, kc_right, kc_up, kc_down, kc_del, kc_lctl, kc_lsh;
static uint32_t mod_shift, mod_ctrl; static int keymap_fd = -1; static uint32_t keymap_size;
static struct wl_resource *PTR[48], *KBD[48], *DDEV[48];
static surf_t *ptr_focus, *kb_focus;
static int out_w = 1280, out_h = 720;
static pid_t kids[8]; static int nkids;

static uint32_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint32_t)(t.tv_sec * 1000u + t.tv_nsec / 1000000u); }
static void reg_add(struct wl_resource **a, int n, struct wl_resource *r) { for (int i = 0; i < n; i++) if (!a[i]) { a[i] = r; return; } }
static void reg_del(struct wl_resource **a, int n, struct wl_resource *r) { for (int i = 0; i < n; i++) if (a[i] == r) a[i] = NULL; }
static surf_t *surf_of(struct wl_resource *r) { return r ? wl_resource_get_user_data(r) : NULL; }

/* ---------- pixels ---------- */
static void put_row(uint32_t *d, const uint32_t *s, int n, int argb) {
    if (!argb) { for (int i = 0; i < n; i++) d[i] = s[i] & 0xFFFFFF; return; }
    for (int i = 0; i < n; i++) {
        uint32_t p = s[i], a = p >> 24;
        if (a == 255) d[i] = p & 0xFFFFFF;
        else if (a == 0) d[i] = d[i];
        else {                                         /* wl ARGB is premultiplied: out = src + dst * (1 - a) */
            uint32_t q = d[i], ia = 255 - a;
            uint32_t r = ((p >> 16) & 255) + (((q >> 16) & 255) * ia + 127) / 255, g = ((p >> 8) & 255) + (((q >> 8) & 255) * ia + 127) / 255, b = (p & 255) + ((q & 255) * ia + 127) / 255;
            if (r > 255) r = 255; if (g > 255) g = 255; if (b > 255) b = 255;
            d[i] = (r << 16) | (g << 8) | b;
        }
    }
}
static int buf_ok(buf_t *b) {
    if (!b || !b->pool || b->w <= 0 || b->h <= 0 || b->stride < b->w * 4 || b->off < 0) return 0;
    uint64_t need = (uint64_t)b->off + (uint64_t)b->stride * (uint64_t)b->h;
    if (need > b->pool->size) return 0;
    struct stat st; if (fstat(b->pool->fd, &st) || (uint64_t)st.st_size < need) return 0;   /* a client that truncated its pool would SIGBUS us */
    return 1;
}

/* ---------- popups ---------- */
static void popup_place(surf_t *p, const pos_t *q) {
    int ptx = q->ax + q->aw / 2, pty = q->ay + q->ah / 2;
    switch (q->anchor) { case 1: pty = q->ay; break; case 2: pty = q->ay + q->ah; break; case 3: ptx = q->ax; break; case 4: ptx = q->ax + q->aw; break;
        case 5: ptx = q->ax; pty = q->ay; break; case 6: ptx = q->ax; pty = q->ay + q->ah; break; case 7: ptx = q->ax + q->aw; pty = q->ay; break; case 8: ptx = q->ax + q->aw; pty = q->ay + q->ah; break; }
    int x = ptx, y = pty;
    switch (q->gravity) { case 3: case 5: case 6: x = ptx - q->w; break; case 4: case 7: case 8: x = ptx; break; default: x = ptx - q->w / 2; }
    switch (q->gravity) { case 1: case 5: case 7: y = pty - q->h; break; case 2: case 6: case 8: y = pty; break; default: y = pty - q->h / 2; }
    x += q->ox; y += q->oy;
    surf_t *t = p->parent; int cw = t ? t->basew : 0, ch = t ? t->baseh : 0;
    if (cw && x + q->w > cw) x = cw - q->w; if (ch && y + q->h > ch) y = ch - q->h;           /* slide back inside the window */
    if (x < 0) x = 0; if (y < 0) y = 0;
    p->px = x; p->py = y;
}
static surf_t *top_of(surf_t *s) { while (s && (s->role == 2 || s->role == 3)) s = s->parent; return s; }

static void blit(uint32_t *cv, int cw, int ch, const surf_t *p, int x, int y, int sox, int soy, int gw, int gh, int x0, int y0, int x1, int y1) {
    for (int row = 0; row < gh; row++) {
        int cy = y + row; if (cy < y0 || cy >= y1 || cy >= ch) continue;
        int sx0 = 0, dx0 = x; if (dx0 < x0) { sx0 = x0 - dx0; dx0 = x0; } int n = gw - sx0; if (dx0 + n > x1) n = x1 - dx0; if (dx0 + n > cw) n = cw - dx0; if (n <= 0) continue;
        put_row(cv + (size_t)cy * cw + dx0, p->base + (size_t)(soy + row) * p->bw + sox + sx0, n, 1);
    }
}
/* subsurfaces of 'par' (bottom to top); (ax, ay) = canvas position of the parent's surface origin */
static void draw_subs(uint32_t *cv, int cw, int ch, const surf_t *par, int ax, int ay, int x0, int y0, int x1, int y1, int depth) {
    if (depth > 8) return;
    int last = -1;
    for (;;) {
        surf_t *best = NULL;
        for (int i = 0; i < MAXS; i++) { surf_t *c = S[i]; if (c && c->role == 3 && c->parent == par && c->z > last && (!best || c->z < best->z)) best = c; }
        if (!best) return;
        last = best->z;
        if (!best->mapped || !best->base) continue;                      /* an unmapped subsurface hides its whole subtree */
        blit(cv, cw, ch, best, ax + best->px, ay + best->py, 0, 0, best->bw, best->bh, x0, y0, x1, y1);
        draw_subs(cv, cw, ch, best, ax + best->px, ay + best->py, x0, y0, x1, y1, depth + 1);
    }
}

static void compose(surf_t *t, int x0, int y0, int x1, int y1) {   /* canvas <- base (+ subsurfaces, popups), only the rectangle given */
    int cw, ch; uint32_t *cv = gui_ext_canvas(t->slot, &cw, &ch); if (!cv || !t->base) return;
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > cw) x1 = cw; if (y1 > ch) y1 = ch; if (x1 <= x0 || y1 <= y0) return;
    int w = t->basew < cw ? t->basew : cw, h = t->baseh < ch ? t->baseh : ch;
    for (int y = y0; y < y1 && y < h; y++) memcpy(cv + (size_t)y * cw + x0, t->base + (size_t)y * t->basew + x0, (size_t)((x1 < w ? x1 : w) - x0) * 4);
    draw_subs(cv, cw, ch, t, t->geo ? -t->gx : 0, t->geo ? -t->gy : 0, x0, y0, x1, y1, 0);
    for (int i = 0; i < MAXS; i++) {
        surf_t *p = S[i]; if (!p || p->role != 2 || p->parent != t || !p->mapped || !p->base) continue;
        int gw = p->geo ? p->gw : p->bw, gh = p->geo ? p->gh : p->bh, ox = p->geo ? p->gx : 0, oy = p->geo ? p->gy : 0;
        blit(cv, cw, ch, p, p->px, p->py, ox, oy, gw, gh, x0, y0, x1, y1);
        draw_subs(cv, cw, ch, p, p->px - ox, p->py - oy, x0, y0, x1, y1, 0);
    }
    gui_ext_dirty();
}
static void recompose(surf_t *t) { if (t && t->role == 1 && t->slot >= 0) compose(t, 0, 0, t->basew, t->baseh); }

static void send_toplevel_configure(surf_t *s, int w, int h) {
    struct wl_array st; wl_array_init(&st);
    if (s->active) { uint32_t *u = wl_array_add(&st, 4); *u = XDG_TOPLEVEL_STATE_ACTIVATED; }
    s->serial = wl_display_next_serial(dpy);
    xdg_toplevel_send_configure(s->tres, w, h, &st); xdg_surface_send_configure(s->xres, s->serial);
    wl_array_release(&st);
}

static void surf_unmap(surf_t *s) {
    if (!s->mapped && s->slot < 0) return;
    s->mapped = 0;
    if (s->role == 1 && s->slot >= 0) { gui_ext_close(s->slot); s->slot = -1; }
    if (s->role == 2 || s->role == 3) recompose(top_of(s));
    if (kb_focus == s) kb_focus = NULL; if (ptr_focus == s) ptr_focus = NULL;
}

/* ---------- commit ---------- */
static void present_toplevel(surf_t *s, buf_t *b) {
    int tw = b->w, th = b->h, ox = 0, oy = 0;
    if (s->geo && s->gw > 0 && s->gh > 0 && s->gx >= 0 && s->gy >= 0 && s->gx + s->gw <= b->w && s->gy + s->gh <= b->h) { tw = s->gw; th = s->gh; ox = s->gx; oy = s->gy; }
    int mw = gui_ext_max_w(), mh = gui_ext_max_h(), cw = tw < mw ? tw : mw, ch = th < mh ? th : mh;
    if ((tw > mw || th > mh) && !s->clamp_sent) { s->clamp_sent = 1; send_toplevel_configure(s, cw, ch); }   /* ask the client to fit the screen */
    int full = 0;
    if (s->slot < 0) {
        const char *t = s->title[0] ? s->title : s->appid[0] ? s->appid : "Linux app";
        s->slot = gui_ext_open("linux app", t, cw, ch);
        if (s->slot < 0) { notify_post("System", "Cannot open window", "Too many apps open (4 max) or the window is too large."); return; }
        full = 1; if (getenv("SAAROS_WL_DEBUG")) fprintf(stderr, "[wl] window opened %dx%d t=%u ms\n", cw, ch, now_ms());
    } else { int ow, oh; gui_ext_canvas(s->slot, &ow, &oh); if (ow != cw || oh != ch) { if (!gui_ext_resize(s->slot, cw, ch)) return; full = 1; } }
    if (!s->base || s->basew != cw || s->baseh != ch) { free(s->base); s->base = calloc((size_t)cw * ch, 4); s->basew = cw; s->baseh = ch; full = 1; if (!s->base) return; for (int i = 0; i < cw * ch; i++) s->base[i] = BG; }
    int rx0 = 0, ry0 = 0, rx1 = cw, ry1 = ch;
    if (!full && s->dmg) { rx0 = s->dx0 - ox; ry0 = s->dy0 - oy; rx1 = s->dx1 - ox; ry1 = s->dy1 - oy; if (rx0 < 0) rx0 = 0; if (ry0 < 0) ry0 = 0; if (rx1 > cw) rx1 = cw; if (ry1 > ch) ry1 = ch; }
    const uint8_t *src = (const uint8_t *)b->pool->data + b->off;
    for (int y = ry0; y < ry1; y++) {
        uint32_t *d = s->base + (size_t)y * cw + rx0; const uint32_t *p = (const uint32_t *)(src + (size_t)(y + oy) * b->stride) + (rx0 + ox);
        if (b->fmt == WL_SHM_FORMAT_ARGB8888) { for (int i = 0; i < rx1 - rx0; i++) d[i] = BG; put_row(d, p, rx1 - rx0, 1); } else put_row(d, p, rx1 - rx0, 0);
    }
    compose(s, rx0, ry0, rx1, ry1); s->mapped = 1; if (!wl_test_up_ms) wl_test_up_ms = now_ms() | 1;
}
static void present_popup(surf_t *p, buf_t *b) {
    if (!p->parent || p->parent->slot < 0) return;
    if (!p->base || p->bw != b->w || p->bh != b->h) { free(p->base); p->base = calloc((size_t)b->w * b->h, 4); p->bw = b->w; p->bh = b->h; if (!p->base) return; p->dmg = 0; }
    const uint8_t *src = (const uint8_t *)b->pool->data + b->off;
    for (int y = 0; y < b->h; y++) memcpy(p->base + (size_t)y * b->w, src + (size_t)y * b->stride, (size_t)b->w * 4);
    p->mapped = 1; surf_t *t = p->parent;
    compose(t, 0, 0, t->basew, t->baseh);
}

static void present_sub(surf_t *p, buf_t *b) {
    if (!p->base || p->bw != b->w || p->bh != b->h) { free(p->base); p->base = calloc((size_t)b->w * b->h, 4); p->bw = b->w; p->bh = b->h; if (!p->base) return; }
    const uint8_t *src = (const uint8_t *)b->pool->data + b->off;
    for (int y = 0; y < b->h; y++) {
        uint32_t *d = p->base + (size_t)y * b->w; memcpy(d, src + (size_t)y * b->stride, (size_t)b->w * 4);
        if (b->fmt == WL_SHM_FORMAT_XRGB8888) for (int x = 0; x < b->w; x++) d[x] |= 0xFF000000u;   /* no alpha channel: opaque */
    }
    p->mapped = 1;                                                       /* the caller recomposes */
}

static void surf_commit(struct wl_client *c, struct wl_resource *r) {
    (void)c; surf_t *s = surf_of(r); if (!s) return;
    fcb_t *f; wl_list_for_each(f, &s->fcbs, link) f->queued = 1;
    if (s->attached) {
        buf_t *b = s->pend; s->pend = NULL; s->attached = 0;
        if (!b) { surf_unmap(s); }
        else if (!buf_ok(b)) { wl_resource_post_error(r, WL_SURFACE_ERROR_INVALID_SIZE /* closest */, "bad buffer"); }
        else if (s->role == 1 && s->configured) {
            s->bw = b->w; s->bh = b->h;
            if (!s->dmg || s->dx1 <= s->dx0) { s->dx0 = s->dy0 = 0; s->dx1 = b->w; s->dy1 = b->h; }
            if (s->dx0 < 0) s->dx0 = 0; if (s->dy0 < 0) s->dy0 = 0; if (s->dx1 > b->w) s->dx1 = b->w; if (s->dy1 > b->h) s->dy1 = b->h;
            present_toplevel(s, b);
        } else if (s->role == 2 && s->configured) { present_popup(s, b); }
        else if (s->role == 3) { present_sub(s, b); recompose(top_of(s)); }
        if (b) wl_buffer_send_release(b->res);
    } else if (s->role == 1 && !s->configured) {                          /* initial commit without a buffer: now the first configure */
        s->configured = 1; send_toplevel_configure(s, 0, 0);
    }
    s->dmg = 0;
}

/* ---------- wl_surface ---------- */
static void s_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void s_attach(struct wl_client *c, struct wl_resource *r, struct wl_resource *buffer, int32_t x, int32_t y) { (void)c; (void)x; (void)y; surf_t *s = surf_of(r); s->pend = buffer ? wl_resource_get_user_data(buffer) : NULL; s->attached = 1; }
static void s_damage(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)c; surf_t *s = surf_of(r); if (w <= 0 || h <= 0) return;
    if (!s->dmg) { s->dx0 = x; s->dy0 = y; s->dx1 = x + w; s->dy1 = y + h; s->dmg = 1; return; }
    if (x < s->dx0) s->dx0 = x; if (y < s->dy0) s->dy0 = y; if (x + w > s->dx1) s->dx1 = x + w; if (y + h > s->dy1) s->dy1 = y + h;
}
static void fcb_destroy(struct wl_resource *r) { fcb_t *f = wl_resource_get_user_data(r); wl_list_remove(&f->link); free(f); }
static void s_frame(struct wl_client *c, struct wl_resource *r, uint32_t id) {
    surf_t *s = surf_of(r); fcb_t *f = calloc(1, sizeof *f); if (!f) { wl_client_post_no_memory(c); return; }
    f->res = wl_resource_create(c, &wl_callback_interface, 1, id); if (!f->res) { free(f); wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(f->res, NULL, f, fcb_destroy); wl_list_insert(s->fcbs.prev, &f->link);
}
static void s_noop_region(struct wl_client *c, struct wl_resource *r, struct wl_resource *g) { (void)c; (void)r; (void)g; }
static void s_transform(struct wl_client *c, struct wl_resource *r, int32_t v) { (void)c; (void)r; (void)v; }
static void s_scale(struct wl_client *c, struct wl_resource *r, int32_t v) { (void)c; (void)r; (void)v; }
static const struct wl_surface_interface surf_impl = { s_destroy, s_attach, s_damage, s_frame, s_noop_region, s_noop_region, surf_commit, s_transform, s_scale, s_damage };
static void surf_free(struct wl_resource *r) {
    surf_t *s = surf_of(r); if (!s) return;
    for (int i = 0; i < MAXS; i++) if (S[i] && (S[i]->role == 2 || S[i]->role == 3) && S[i]->parent == s) { S[i]->parent = NULL; S[i]->mapped = 0; }
    if (s->sub) wl_resource_set_user_data(s->sub, NULL);              /* the wl_subsurface object may outlive its surface */
    { surf_t *t = s->role == 3 ? top_of(s) : NULL; surf_unmap(s); if (t) { s->parent = NULL; recompose(t); } }
    if (ptr_focus == s) ptr_focus = NULL; if (kb_focus == s) kb_focus = NULL;
    { fcb_t *f, *t; wl_list_for_each_safe(f, t, &s->fcbs, link) { wl_list_remove(&f->link); wl_list_init(&f->link); } }   /* callbacks outlive the surface: detach them from its list */
    for (int i = 0; i < MAXS; i++) if (S[i] == s) S[i] = NULL;
    free(s->base); free(s);
}
/* ---------- wl_subcompositor ----------
 * Limits: position, order and content apply immediately (sync mode is not cached until the parent commits); subsurfaces take no input
 * of their own, events go to the window underneath. */
static void sub_free(struct wl_resource *r) {
    surf_t *s = wl_resource_get_user_data(r); if (!s) return;
    surf_t *t = top_of(s); s->sub = NULL; s->role = 0; s->mapped = 0; s->parent = NULL; recompose(t);
}
static void sub_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void sub_position(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y) { (void)c; surf_t *s = wl_resource_get_user_data(r); if (!s) return; s->px = x; s->py = y; recompose(top_of(s)); }
static void sub_restack(struct wl_resource *r, struct wl_resource *ref, int above) {
    surf_t *s = wl_resource_get_user_data(r), *o = surf_of(ref); if (!s || !o || s == o) return;
    if (o == s->parent) s->z = 0;                                        /* relative to the parent: bottom of the stack (never below the parent) */
    else if (o->role == 3 && o->parent == s->parent) s->z = o->z + (above ? 1 : 0);
    else return;
    for (int i = 0; i < MAXS; i++) { surf_t *c = S[i]; if (c && c != s && c->role == 3 && c->parent == s->parent && c->z >= s->z) c->z++; }
    recompose(top_of(s));
}
static void sub_above(struct wl_client *c, struct wl_resource *r, struct wl_resource *ref) { (void)c; sub_restack(r, ref, 1); }
static void sub_below(struct wl_client *c, struct wl_resource *r, struct wl_resource *ref) { (void)c; sub_restack(r, ref, 0); }
static void sub_mode(struct wl_client *c, struct wl_resource *r) { (void)c; (void)r; }
static const struct wl_subsurface_interface sub_impl = { sub_destroy, sub_position, sub_above, sub_below, sub_mode, sub_mode };
static void subc_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void subc_get(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *surface, struct wl_resource *parent) {
    surf_t *s = surf_of(surface), *p = surf_of(parent); if (!s || !p) return;
    int cycle = 0; surf_t *q = p; for (int i = 0; q && i < MAXS; i++, q = q->parent) if (q == s) cycle = 1;
    if (s->role || s->sub || cycle) { wl_resource_post_error(r, WL_SUBCOMPOSITOR_ERROR_BAD_SURFACE, "surface cannot become a subsurface"); return; }
    s->sub = wl_resource_create(c, &wl_subsurface_interface, 1, id); if (!s->sub) { wl_client_post_no_memory(c); return; }
    int z = 0; for (int i = 0; i < MAXS; i++) if (S[i] && S[i]->role == 3 && S[i]->parent == p && S[i]->z >= z) z = S[i]->z + 1;
    s->role = 3; s->parent = p; s->px = s->py = 0; s->z = z;
    wl_resource_set_implementation(s->sub, &sub_impl, s, sub_free);
}
static const struct wl_subcompositor_interface subc_impl = { subc_destroy, subc_get };
static void bind_subc(struct wl_client *c, void *d, uint32_t v, uint32_t id) { (void)d; (void)v; struct wl_resource *r = wl_resource_create(c, &wl_subcompositor_interface, 1, id); if (!r) { wl_client_post_no_memory(c); return; } wl_resource_set_implementation(r, &subc_impl, NULL, NULL); }

static void region_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void region_rect(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y, int32_t w, int32_t h) { (void)c; (void)r; (void)x; (void)y; (void)w; (void)h; }
static const struct wl_region_interface region_impl = { region_destroy, region_rect, region_rect };
static void comp_create_surface(struct wl_client *c, struct wl_resource *r, uint32_t id) {
    int slot = -1; for (int i = 0; i < MAXS; i++) if (!S[i]) { slot = i; break; }
    if (slot < 0) { wl_client_post_no_memory(c); return; }
    surf_t *s = calloc(1, sizeof *s); if (!s) { wl_client_post_no_memory(c); return; }
    s->res = wl_resource_create(c, &wl_surface_interface, wl_resource_get_version(r), id); if (!s->res) { free(s); wl_client_post_no_memory(c); return; }
    s->cl = c; s->slot = -1; wl_list_init(&s->fcbs); S[slot] = s;
    wl_resource_set_implementation(s->res, &surf_impl, s, surf_free);
}
static void comp_create_region(struct wl_client *c, struct wl_resource *r, uint32_t id) {
    struct wl_resource *g = wl_resource_create(c, &wl_region_interface, wl_resource_get_version(r), id); if (!g) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(g, &region_impl, NULL, NULL);
}
static const struct wl_compositor_interface comp_impl = { comp_create_surface, comp_create_region };
static void bind_comp(struct wl_client *c, void *d, uint32_t v, uint32_t id) { (void)d; struct wl_resource *r = wl_resource_create(c, &wl_compositor_interface, v < 4 ? v : 4, id); if (!r) { wl_client_post_no_memory(c); return; } wl_resource_set_implementation(r, &comp_impl, NULL, NULL); }

/* ---------- wl_shm ---------- */
static void pool_unref(pool_t *p) { if (--p->refs > 0) return; if (p->data && p->data != MAP_FAILED) munmap(p->data, p->size); if (p->fd >= 0) close(p->fd); free(p); }
static void buffer_destroy_req(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static const struct wl_buffer_interface buffer_impl = { buffer_destroy_req };
static void buffer_free(struct wl_resource *r) { buf_t *b = wl_resource_get_user_data(r);
    for (int i = 0; i < MAXS; i++) if (S[i] && S[i]->pend == b) { S[i]->pend = NULL; }
    pool_unref(b->pool); free(b); }
static void pool_create_buffer(struct wl_client *c, struct wl_resource *r, uint32_t id, int32_t off, int32_t w, int32_t h, int32_t stride, uint32_t fmt) {
    pool_t *p = wl_resource_get_user_data(r);
    if (fmt != WL_SHM_FORMAT_ARGB8888 && fmt != WL_SHM_FORMAT_XRGB8888) { wl_resource_post_error(r, WL_SHM_ERROR_INVALID_FORMAT, "unsupported format"); return; }
    if (off < 0 || w <= 0 || h <= 0 || w > 16384 || h > 16384 || stride < w * 4 || (uint64_t)off + (uint64_t)stride * (uint64_t)h > p->size) { wl_resource_post_error(r, WL_SHM_ERROR_INVALID_STRIDE, "invalid buffer geometry"); return; }
    buf_t *b = calloc(1, sizeof *b); if (!b) { wl_client_post_no_memory(c); return; }
    b->res = wl_resource_create(c, &wl_buffer_interface, 1, id); if (!b->res) { free(b); wl_client_post_no_memory(c); return; }
    b->pool = p; p->refs++; b->off = off; b->w = w; b->h = h; b->stride = stride; b->fmt = fmt;
    wl_resource_set_implementation(b->res, &buffer_impl, b, buffer_free);
}
static void pool_destroy_req(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void pool_resize(struct wl_client *c, struct wl_resource *r, int32_t size) {
    (void)c; pool_t *p = wl_resource_get_user_data(r); if (size < 0 || (size_t)size < p->size) { wl_resource_post_error(r, WL_SHM_ERROR_INVALID_STRIDE, "pool may only grow"); return; }
    void *n = mmap(NULL, (size_t)size, PROT_READ, MAP_SHARED, p->fd, 0); if (n == MAP_FAILED) { wl_resource_post_error(r, WL_SHM_ERROR_INVALID_FD, "mmap failed"); return; }
    munmap(p->data, p->size); p->data = n; p->size = (size_t)size;
}
static const struct wl_shm_pool_interface pool_impl = { pool_create_buffer, pool_destroy_req, pool_resize };
static void pool_free(struct wl_resource *r) { pool_unref(wl_resource_get_user_data(r)); }
static void shm_create_pool(struct wl_client *c, struct wl_resource *r, uint32_t id, int32_t fd, int32_t size) {
    if (size <= 0) { wl_resource_post_error(r, WL_SHM_ERROR_INVALID_STRIDE, "bad pool size"); close(fd); return; }
    pool_t *p = calloc(1, sizeof *p); if (!p) { close(fd); wl_client_post_no_memory(c); return; }
    p->fd = fd; p->size = (size_t)size; p->refs = 1; p->data = mmap(NULL, p->size, PROT_READ, MAP_SHARED, fd, 0);
    if (p->data == MAP_FAILED) { wl_resource_post_error(r, WL_SHM_ERROR_INVALID_FD, "mmap failed"); close(fd); free(p); return; }
    p->res = wl_resource_create(c, &wl_shm_pool_interface, wl_resource_get_version(r), id); if (!p->res) { munmap(p->data, p->size); close(fd); free(p); wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(p->res, &pool_impl, p, pool_free);
}
static const struct wl_shm_interface shm_impl = { shm_create_pool };
static void bind_shm(struct wl_client *c, void *d, uint32_t v, uint32_t id) { (void)d; struct wl_resource *r = wl_resource_create(c, &wl_shm_interface, v < 1 ? v : 1, id); if (!r) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(r, &shm_impl, NULL, NULL); wl_shm_send_format(r, WL_SHM_FORMAT_ARGB8888); wl_shm_send_format(r, WL_SHM_FORMAT_XRGB8888); }

/* ---------- xdg_shell ---------- */
static void pos_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void pos_size(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h) { (void)c; pos_t *p = wl_resource_get_user_data(r); p->w = w; p->h = h; }
static void pos_arect(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y, int32_t w, int32_t h) { (void)c; pos_t *p = wl_resource_get_user_data(r); p->ax = x; p->ay = y; p->aw = w; p->ah = h; }
static void pos_anchor(struct wl_client *c, struct wl_resource *r, uint32_t a) { (void)c; ((pos_t *)wl_resource_get_user_data(r))->anchor = a; }
static void pos_grav(struct wl_client *c, struct wl_resource *r, uint32_t a) { (void)c; ((pos_t *)wl_resource_get_user_data(r))->gravity = a; }
static void pos_cadj(struct wl_client *c, struct wl_resource *r, uint32_t a) { (void)c; (void)r; (void)a; }
static void pos_off(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y) { (void)c; pos_t *p = wl_resource_get_user_data(r); p->ox = x; p->oy = y; }
static void pos_react(struct wl_client *c, struct wl_resource *r) { (void)c; (void)r; }
static void pos_psize(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h) { (void)c; (void)r; (void)w; (void)h; }
static void pos_pcfg(struct wl_client *c, struct wl_resource *r, uint32_t s) { (void)c; (void)r; (void)s; }
static const struct xdg_positioner_interface pos_impl = { pos_destroy, pos_size, pos_arect, pos_anchor, pos_grav, pos_cadj, pos_off, pos_react, pos_psize, pos_pcfg };
static void pos_free(struct wl_resource *r) { free(wl_resource_get_user_data(r)); }

static void top_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void top_free(struct wl_resource *r) { surf_t *s = wl_resource_get_user_data(r); if (!s) return; s->tres = NULL; s->role = 0; surf_unmap(s); s->configured = 0; s->clamp_sent = 0; }
static void top_parent(struct wl_client *c, struct wl_resource *r, struct wl_resource *p) { (void)c; (void)r; (void)p; }
static void ascii_title(char *d, size_t n, const char *t) {          /* the desktop font is ASCII only: every UTF-8 sequence becomes one '-' */
    size_t k = 0; for (const unsigned char *p = (const unsigned char *)t; *p && k + 1 < n; p++) { if (*p < 0x80) d[k++] = (char)*p; else if (*p >= 0xC0) d[k++] = '-'; }
    d[k] = 0; }
static void top_title(struct wl_client *c, struct wl_resource *r, const char *t) { (void)c; surf_t *s = wl_resource_get_user_data(r); ascii_title(s->title, sizeof s->title, t); if (s->slot >= 0) gui_ext_title(s->slot, s->title); }
static void top_appid(struct wl_client *c, struct wl_resource *r, const char *t) { (void)c; surf_t *s = wl_resource_get_user_data(r); snprintf(s->appid, sizeof s->appid, "%s", t); }
static void top_menu(struct wl_client *c, struct wl_resource *r, struct wl_resource *st, uint32_t se, int32_t x, int32_t y) { (void)c; (void)r; (void)st; (void)se; (void)x; (void)y; }
static void top_move(struct wl_client *c, struct wl_resource *r, struct wl_resource *st, uint32_t se) { (void)c; (void)r; (void)st; (void)se; }
static void top_resize(struct wl_client *c, struct wl_resource *r, struct wl_resource *st, uint32_t se, uint32_t e) { (void)c; (void)r; (void)st; (void)se; (void)e; }
static void top_max(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h) { (void)c; surf_t *s = wl_resource_get_user_data(r); s->maxw = w; s->maxh = h; }
static void top_min(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h) { (void)c; surf_t *s = wl_resource_get_user_data(r); s->minw = w; s->minh = h; }
static void top_nop(struct wl_client *c, struct wl_resource *r) { (void)c; (void)r; }
static void top_fs(struct wl_client *c, struct wl_resource *r, struct wl_resource *o) { (void)c; (void)r; (void)o; }
static const struct xdg_toplevel_interface top_impl = { top_destroy, top_parent, top_title, top_appid, top_menu, top_move, top_resize, top_max, top_min, top_nop, top_nop, top_fs, top_nop, top_nop };

static void pop_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void pop_grab(struct wl_client *c, struct wl_resource *r, struct wl_resource *st, uint32_t se) { (void)c; (void)st; (void)se; surf_t *s = wl_resource_get_user_data(r); if (s) s->popup_grab = 1; }
static void pop_repos(struct wl_client *c, struct wl_resource *r, struct wl_resource *p, uint32_t tok) { (void)c; surf_t *s = wl_resource_get_user_data(r); if (!s) return;
    pos_t *q = wl_resource_get_user_data(p); popup_place(s, q); xdg_popup_send_repositioned(r, tok); xdg_popup_send_configure(r, s->px, s->py, q->w, q->h); s->serial = wl_display_next_serial(dpy); xdg_surface_send_configure(s->xres, s->serial); }
static const struct xdg_popup_interface pop_impl = { pop_destroy, pop_grab, pop_repos };
static void pop_free(struct wl_resource *r) { surf_t *s = wl_resource_get_user_data(r); if (!s) return; s->pres = NULL; s->role = 0; surf_unmap(s); s->configured = 0; }

static void xs_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void xs_free(struct wl_resource *r) { surf_t *s = wl_resource_get_user_data(r); if (s) { s->xres = NULL; } }
static void xs_toplevel(struct wl_client *c, struct wl_resource *r, uint32_t id) {
    surf_t *s = wl_resource_get_user_data(r); if (!s) return;
    if (s->role) { wl_resource_post_error(r, XDG_WM_BASE_ERROR_ROLE, "surface already has a role"); return; }
    s->tres = wl_resource_create(c, &xdg_toplevel_interface, wl_resource_get_version(r), id); if (!s->tres) { wl_client_post_no_memory(c); return; }
    s->role = 1; wl_resource_set_implementation(s->tres, &top_impl, s, top_free);
}
static void xs_popup(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *parent, struct wl_resource *positioner) {
    surf_t *s = wl_resource_get_user_data(r), *p = parent ? wl_resource_get_user_data(parent) : NULL; if (!s) return;
    if (s->role) { wl_resource_post_error(r, XDG_WM_BASE_ERROR_ROLE, "surface already has a role"); return; }
    s->pres = wl_resource_create(c, &xdg_popup_interface, wl_resource_get_version(r), id); if (!s->pres) { wl_client_post_no_memory(c); return; }
    s->role = 2; wl_resource_set_implementation(s->pres, &pop_impl, s, pop_free);
    if (!p || !top_of(p) || top_of(p)->slot < 0) { s->configured = 0; xdg_popup_send_popup_done(s->pres); return; }
    s->parent = top_of(p); pos_t *q = wl_resource_get_user_data(positioner);
    pos_t qq = *q; q = &qq;
    if (p->role == 2) { qq.ax += p->px; qq.ay += p->py; }                               /* popup of a popup: coordinates inside the toplevel */
    popup_place(s, q); s->configured = 1;
    xdg_popup_send_configure(s->pres, s->px, s->py, q->w, q->h); s->serial = wl_display_next_serial(dpy); xdg_surface_send_configure(r, s->serial);
}
static void xs_geometry(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y, int32_t w, int32_t h) { (void)c; surf_t *s = wl_resource_get_user_data(r); if (!s || w <= 0 || h <= 0) return; s->geo = 1; s->gx = x; s->gy = y; s->gw = w; s->gh = h; }
static void xs_ack(struct wl_client *c, struct wl_resource *r, uint32_t serial) { (void)c; (void)r; (void)serial; }
static const struct xdg_surface_interface xs_impl = { xs_destroy, xs_toplevel, xs_popup, xs_geometry, xs_ack };

static void wm_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void wm_positioner(struct wl_client *c, struct wl_resource *r, uint32_t id) {
    pos_t *p = calloc(1, sizeof *p); if (!p) { wl_client_post_no_memory(c); return; }
    struct wl_resource *q = wl_resource_create(c, &xdg_positioner_interface, wl_resource_get_version(r), id); if (!q) { free(p); wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(q, &pos_impl, p, pos_free);
}
static void wm_xdg_surface(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *surface) {
    surf_t *s = surf_of(surface); if (!s) return;
    if (s->xres) { wl_resource_post_error(r, XDG_WM_BASE_ERROR_ROLE, "xdg_surface exists"); return; }
    s->xres = wl_resource_create(c, &xdg_surface_interface, wl_resource_get_version(r), id); if (!s->xres) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(s->xres, &xs_impl, s, xs_free);
}
static void wm_pong(struct wl_client *c, struct wl_resource *r, uint32_t s) { (void)c; (void)r; (void)s; }
static const struct xdg_wm_base_interface wm_impl = { wm_destroy, wm_positioner, wm_xdg_surface, wm_pong };
static void bind_wm(struct wl_client *c, void *d, uint32_t v, uint32_t id) { (void)d; struct wl_resource *r = wl_resource_create(c, &xdg_wm_base_interface, v < 5 ? v : 5, id); if (!r) { wl_client_post_no_memory(c); return; } wl_resource_set_implementation(r, &wm_impl, NULL, NULL); }

/* ---------- xdg-decoration: always server side (the SaarOS title bar), so GTK/Qt do not draw their own ---------- */
static void dec_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void dec_mode(struct wl_client *c, struct wl_resource *r, uint32_t m) { (void)c; (void)m; zxdg_toplevel_decoration_v1_send_configure(r, ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE); }
static void dec_unset(struct wl_client *c, struct wl_resource *r) { (void)c; zxdg_toplevel_decoration_v1_send_configure(r, ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE); }
static const struct zxdg_toplevel_decoration_v1_interface dec_impl = { dec_destroy, dec_mode, dec_unset };
static void dm_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void dm_get(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *top) {
    struct wl_resource *d = wl_resource_create(c, &zxdg_toplevel_decoration_v1_interface, wl_resource_get_version(r), id); if (!d) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(d, &dec_impl, wl_resource_get_user_data(top), NULL); zxdg_toplevel_decoration_v1_send_configure(d, ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
}
static const struct zxdg_decoration_manager_v1_interface dm_impl = { dm_destroy, dm_get };
static void bind_dm(struct wl_client *c, void *d, uint32_t v, uint32_t id) { (void)d; struct wl_resource *r = wl_resource_create(c, &zxdg_decoration_manager_v1_interface, 1, id); (void)v; if (!r) { wl_client_post_no_memory(c); return; } wl_resource_set_implementation(r, &dm_impl, NULL, NULL); }

/* ---------- wl_output ---------- */
static void out_release(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static const struct wl_output_interface out_impl = { out_release };
static void bind_out(struct wl_client *c, void *d, uint32_t v, uint32_t id) { (void)d; struct wl_resource *r = wl_resource_create(c, &wl_output_interface, v < 3 ? v : 3, id); if (!r) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(r, &out_impl, NULL, NULL);
    wl_output_send_geometry(r, 0, 0, out_w * 254 / 960, out_h * 254 / 960, WL_OUTPUT_SUBPIXEL_UNKNOWN, "SaarOS", "Display", WL_OUTPUT_TRANSFORM_NORMAL);
    wl_output_send_mode(r, WL_OUTPUT_MODE_CURRENT | WL_OUTPUT_MODE_PREFERRED, out_w, out_h, 60000);
    if (wl_resource_get_version(r) >= 2) { wl_output_send_scale(r, 1); wl_output_send_done(r); } }

/* ---------- seat ---------- */
static void ptr_set_cursor(struct wl_client *c, struct wl_resource *r, uint32_t se, struct wl_resource *s, int32_t x, int32_t y) { (void)c; (void)r; (void)se; (void)s; (void)x; (void)y; }
static void ptr_release(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static const struct wl_pointer_interface ptr_impl = { ptr_set_cursor, ptr_release };
static void ptr_free(struct wl_resource *r) { reg_del(PTR, 48, r); }
static void kbd_release(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static const struct wl_keyboard_interface kbd_impl = { kbd_release };
static void kbd_free(struct wl_resource *r) { reg_del(KBD, 48, r); }
static void seat_release(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void seat_pointer(struct wl_client *c, struct wl_resource *r, uint32_t id) {
    struct wl_resource *p = wl_resource_create(c, &wl_pointer_interface, wl_resource_get_version(r), id); if (!p) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(p, &ptr_impl, NULL, ptr_free); reg_add(PTR, 48, p);
}
static void seat_keyboard(struct wl_client *c, struct wl_resource *r, uint32_t id) {
    struct wl_resource *k = wl_resource_create(c, &wl_keyboard_interface, wl_resource_get_version(r), id); if (!k) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(k, &kbd_impl, NULL, kbd_free); reg_add(KBD, 48, k);
    if (keymap_fd >= 0) wl_keyboard_send_keymap(k, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, keymap_fd, keymap_size);
    if (wl_resource_get_version(k) >= 4) wl_keyboard_send_repeat_info(k, 0, 0);            /* the desktop already sends auto-repeated keys */
    if (kb_focus && kb_focus->cl == c) { uint32_t sr = wl_display_next_serial(dpy); struct wl_array a; wl_array_init(&a); wl_keyboard_send_enter(k, sr, kb_focus->res, &a); wl_array_release(&a); }
}
static void seat_touch(struct wl_client *c, struct wl_resource *r, uint32_t id) { (void)c; (void)r; (void)id; wl_resource_post_error(r, WL_SEAT_ERROR_MISSING_CAPABILITY, "no touch"); }
static const struct wl_seat_interface seat_impl = { seat_pointer, seat_keyboard, seat_touch, seat_release };
static void bind_seat(struct wl_client *c, void *d, uint32_t v, uint32_t id) { (void)d; struct wl_resource *r = wl_resource_create(c, &wl_seat_interface, v < 7 ? v : 7, id); if (!r) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(r, &seat_impl, NULL, NULL); wl_seat_send_capabilities(r, WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD); if (v >= 2) wl_seat_send_name(r, "seat0"); }

/* ---------- clipboard (wl_data_device_manager): copy/paste between Wayland apps; no drag and drop ---------- */
typedef struct dsrc { struct wl_resource *res; char *mime[16]; int n; } dsrc_t;
static dsrc_t *selection;
typedef struct { dsrc_t *src; } doffer_t;
static void dsrc_offer(struct wl_client *c, struct wl_resource *r, const char *m) { (void)c; dsrc_t *s = wl_resource_get_user_data(r); if (s->n < 16) { s->mime[s->n] = strdup(m); if (s->mime[s->n]) s->n++; } }
static void dsrc_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void dsrc_actions(struct wl_client *c, struct wl_resource *r, uint32_t a) { (void)c; (void)r; (void)a; }
static const struct wl_data_source_interface dsrc_impl = { dsrc_offer, dsrc_destroy, dsrc_actions };
static void dsrc_free(struct wl_resource *r) { dsrc_t *s = wl_resource_get_user_data(r); if (selection == s) selection = NULL; for (int i = 0; i < s->n; i++) free(s->mime[i]); free(s); }
static void doff_accept(struct wl_client *c, struct wl_resource *r, uint32_t se, const char *m) { (void)c; (void)r; (void)se; (void)m; }
static void doff_receive(struct wl_client *c, struct wl_resource *r, const char *m, int32_t fd) {
    (void)c; doffer_t *o = wl_resource_get_user_data(r);
    if (o && o->src && selection == o->src) wl_data_source_send_send(o->src->res, m, fd);
    close(fd);
}
static void doff_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void doff_finish(struct wl_client *c, struct wl_resource *r) { (void)c; (void)r; }
static void doff_actions(struct wl_client *c, struct wl_resource *r, uint32_t a, uint32_t p) { (void)c; (void)r; (void)a; (void)p; }
static const struct wl_data_offer_interface doff_impl = { doff_accept, doff_receive, doff_destroy, doff_finish, doff_actions };
static void doff_free(struct wl_resource *r) { free(wl_resource_get_user_data(r)); }
static void ddev_announce(struct wl_resource *dev) {
    if (!selection) { wl_data_device_send_selection(dev, NULL); return; }
    struct wl_client *c = wl_resource_get_client(dev);
    struct wl_resource *o = wl_resource_create(c, &wl_data_offer_interface, wl_resource_get_version(dev), 0); if (!o) return;
    doffer_t *d = calloc(1, sizeof *d); if (!d) { wl_resource_destroy(o); return; } d->src = selection;
    wl_resource_set_implementation(o, &doff_impl, d, doff_free);
    wl_data_device_send_data_offer(dev, o); for (int i = 0; i < selection->n; i++) wl_data_offer_send_offer(o, selection->mime[i]);
    wl_data_device_send_selection(dev, o);
}
static void ddev_start_drag(struct wl_client *c, struct wl_resource *r, struct wl_resource *s, struct wl_resource *o, struct wl_resource *i, uint32_t se) { (void)c; (void)r; (void)s; (void)o; (void)i; (void)se; }
static void ddev_set_sel(struct wl_client *c, struct wl_resource *r, struct wl_resource *src, uint32_t se) {
    (void)c; (void)r; (void)se; dsrc_t *n = src ? wl_resource_get_user_data(src) : NULL;
    if (selection && selection != n) wl_data_source_send_cancelled(selection->res);
    selection = n;
    for (int i = 0; i < 48; i++) if (DDEV[i]) ddev_announce(DDEV[i]);
}
static void ddev_release(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static const struct wl_data_device_interface ddev_impl = { ddev_start_drag, ddev_set_sel, ddev_release };
static void ddev_free(struct wl_resource *r) { reg_del(DDEV, 48, r); }
static void ddm_create_source(struct wl_client *c, struct wl_resource *r, uint32_t id) {
    dsrc_t *s = calloc(1, sizeof *s); if (!s) { wl_client_post_no_memory(c); return; }
    s->res = wl_resource_create(c, &wl_data_source_interface, wl_resource_get_version(r), id); if (!s->res) { free(s); wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(s->res, &dsrc_impl, s, dsrc_free);
}
static void ddm_get_device(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *seat) {
    (void)seat; struct wl_resource *d = wl_resource_create(c, &wl_data_device_interface, wl_resource_get_version(r), id); if (!d) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(d, &ddev_impl, NULL, ddev_free); reg_add(DDEV, 48, d); ddev_announce(d);
}
static const struct wl_data_device_manager_interface ddm_impl = { ddm_create_source, ddm_get_device };
static void bind_ddm(struct wl_client *c, void *d, uint32_t v, uint32_t id) { (void)d; struct wl_resource *r = wl_resource_create(c, &wl_data_device_manager_interface, v < 3 ? v : 3, id); if (!r) { wl_client_post_no_memory(c); return; } wl_resource_set_implementation(r, &ddm_impl, NULL, NULL); }

/* ---------- input: desktop events -> wayland events ---------- */
static void kbd_enter(surf_t *s) {
    kb_focus = s; if (!s) return;
    uint32_t sr = wl_display_next_serial(dpy); struct wl_array a; wl_array_init(&a);
    for (int i = 0; i < 48; i++) if (KBD[i] && wl_resource_get_client(KBD[i]) == s->cl) { wl_keyboard_send_enter(KBD[i], sr, s->res, &a); wl_keyboard_send_modifiers(KBD[i], sr, 0, 0, 0, 0); }
    wl_array_release(&a);
    for (int i = 0; i < 48; i++) if (DDEV[i] && wl_resource_get_client(DDEV[i]) == s->cl) ddev_announce(DDEV[i]);
}
static void kbd_leave(surf_t *s) {
    if (!s) return; uint32_t sr = wl_display_next_serial(dpy);
    for (int i = 0; i < 48; i++) if (KBD[i] && wl_resource_get_client(KBD[i]) == s->cl) wl_keyboard_send_leave(KBD[i], sr, s->res);
}
static void ptr_send_enter(surf_t *s, int lx, int ly) {
    ptr_focus = s; uint32_t sr = wl_display_next_serial(dpy);
    for (int i = 0; i < 48; i++) if (PTR[i] && wl_resource_get_client(PTR[i]) == s->cl) { wl_pointer_send_enter(PTR[i], sr, s->res, wl_fixed_from_int(lx), wl_fixed_from_int(ly)); if (wl_resource_get_version(PTR[i]) >= 5) wl_pointer_send_frame(PTR[i]); }
}
static void ptr_send_leave(surf_t *s) {
    if (!s) return; uint32_t sr = wl_display_next_serial(dpy);
    for (int i = 0; i < 48; i++) if (PTR[i] && wl_resource_get_client(PTR[i]) == s->cl) { wl_pointer_send_leave(PTR[i], sr, s->res); if (wl_resource_get_version(PTR[i]) >= 5) wl_pointer_send_frame(PTR[i]); }
}
static surf_t *hit(surf_t *t, int x, int y, int *lx, int *ly) {      /* topmost popup under the pointer, else the toplevel */
    for (int i = MAXS - 1; i >= 0; i--) {
        surf_t *p = S[i]; if (!p || p->role != 2 || p->parent != t || !p->mapped) continue;
        int gw = p->geo ? p->gw : p->bw, gh = p->geo ? p->gh : p->bh, ox = p->geo ? p->gx : 0, oy = p->geo ? p->gy : 0;
        if (x >= p->px && x < p->px + gw && y >= p->py && y < p->py + gh) { *lx = x - p->px + ox; *ly = y - p->py + oy; return p; }
    }
    *lx = x + (t->geo ? t->gx : 0); *ly = y + (t->geo ? t->gy : 0); return t;
}
static int popups_open(surf_t *t) { int n = 0; for (int i = 0; i < MAXS; i++) if (S[i] && S[i]->role == 2 && S[i]->parent == t && S[i]->mapped) n++; return n; }
static void popups_dismiss(surf_t *t) { for (int i = 0; i < MAXS; i++) if (S[i] && S[i]->role == 2 && S[i]->parent == t && S[i]->mapped && S[i]->pres) xdg_popup_send_popup_done(S[i]->pres); }
static void ptr_move(surf_t *t, int x, int y) {
    uint32_t tm = now_ms();
    if (x < 0 || y < 0) { if (ptr_focus && top_of(ptr_focus) == t) { ptr_send_leave(ptr_focus); ptr_focus = NULL; } return; }
    int lx, ly; surf_t *h = hit(t, x, y, &lx, &ly);
    if (ptr_focus != h) { if (ptr_focus) ptr_send_leave(ptr_focus); ptr_send_enter(h, lx, ly); }
    for (int i = 0; i < 48; i++) if (PTR[i] && wl_resource_get_client(PTR[i]) == h->cl) { wl_pointer_send_motion(PTR[i], tm, wl_fixed_from_int(lx), wl_fixed_from_int(ly)); if (wl_resource_get_version(PTR[i]) >= 5) wl_pointer_send_frame(PTR[i]); }
}
static void ptr_button(surf_t *t, int x, int y, uint32_t btn, int down) {
    ptr_move(t, x, y); if (!ptr_focus || top_of(ptr_focus) != t) return;
    if (down && popups_open(t)) { int lx, ly; surf_t *h = hit(t, x, y, &lx, &ly); if (h->role != 2) { popups_dismiss(t); } }
    uint32_t sr = wl_display_next_serial(dpy), tm = now_ms();
    for (int i = 0; i < 48; i++) if (PTR[i] && wl_resource_get_client(PTR[i]) == ptr_focus->cl) { wl_pointer_send_button(PTR[i], sr, tm, btn, down ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED); if (wl_resource_get_version(PTR[i]) >= 5) wl_pointer_send_frame(PTR[i]); }
}
static void send_mods(surf_t *f, uint32_t dep) { uint32_t sr = wl_display_next_serial(dpy); for (int i = 0; i < 48; i++) if (KBD[i] && wl_resource_get_client(KBD[i]) == f->cl) wl_keyboard_send_modifiers(KBD[i], sr, dep, 0, 0, 0); }
static void send_key(surf_t *f, int xkb_kc, int down) { uint32_t sr = wl_display_next_serial(dpy), tm = now_ms();
    for (int i = 0; i < 48; i++) if (KBD[i] && wl_resource_get_client(KBD[i]) == f->cl) wl_keyboard_send_key(KBD[i], sr, tm, (uint32_t)(xkb_kc - 8), down ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED); }
static void key_char(surf_t *f, int c) {
    int kc = 0, shift = 0, ctrl = 0;
    if (c >= 0x80 && c <= 0x83) kc = c == 0x80 ? kc_left : c == 0x81 ? kc_right : c == 0x82 ? kc_up : kc_down;
    else if (c == 0x84) kc = kc_del; else if (c == 0x85) kc = kc_home; else if (c == 0x86) kc = kc_end; else if (c == 0x87) kc = kc_pgup; else if (c == 0x88) kc = kc_pgdn;
    else if (c >= 0xA0 && c <= 0xAB) kc = kc_fn[c - 0xA0];
    else if (c == '\n' || c == '\r') kc = kc_ret; else if (c == 8) kc = kc_bks; else if (c == 9) kc = kc_tab; else if (c == 27) kc = kc_esc; else if (c == 127) kc = kc_del;
    else if (c >= 1 && c <= 26) { kc = kc_of['a' + c - 1]; ctrl = 1; }
    else if (c >= 32 && c < 127) { kc = kc_of[c]; shift = sh_of[c]; }
    if (getenv("SAAROS_WL_DEBUG")) fprintf(stderr, "[wl] char 0x%x -> xkb keycode %d\n", c, kc);
    if (!kc) return;
    uint32_t mods = (shift ? mod_shift : 0) | (ctrl ? mod_ctrl : 0);
    if (mods) send_mods(f, mods);
    if (ctrl) send_key(f, kc_lctl, 1); if (shift) send_key(f, kc_lsh, 1);
    send_key(f, kc, 1); send_key(f, kc, 0);
    if (shift) send_key(f, kc_lsh, 0); if (ctrl) send_key(f, kc_lctl, 0);
    if (mods) send_mods(f, 0);
}
static void kill_client_slot(surf_t *s) { struct wl_client *c = s->cl; wl_client_destroy(c); }

static void drain_input(void) {
    surf_t *want = NULL;
    for (int i = 0; i < MAXS; i++) { surf_t *s = S[i]; if (s && s->role == 1 && s->slot >= 0 && gui_ext_focused(s->slot)) want = s; }
    if (want != kb_focus && !(kb_focus && kb_focus->role == 2)) {
        if (kb_focus) { kbd_leave(kb_focus); if (kb_focus->role == 1 && kb_focus->tres) { kb_focus->active = 0; send_toplevel_configure(kb_focus, 0, 0); } }
        if (want) { want->active = 1; send_toplevel_configure(want, 0, 0); kbd_enter(want); } else kb_focus = NULL;
    }
    for (int i = 0; i < MAXS; i++) {
        surf_t *s = S[i]; if (!s || s->role != 1 || s->slot < 0) continue;
        { int rw, rh; if (gui_ext_wanted(s->slot, &rw, &rh)) { s->clamp_sent = 0; send_toplevel_configure(s, rw, rh); } }     /* snap / maximize / restore */
        gev_t e; int guard = 0, sl = s->slot;
        while (guard++ < 64 && S[i] == s && s->slot == sl && gui_ext_event(sl, &e)) {
            switch (e.type) {
            case E_MOVE: ptr_move(s, e.a, e.b); break;
            case E_DOWN: ptr_button(s, e.a, e.b, BTN_LEFT_, 1); break;
            case E_UP: ptr_button(s, e.a, e.b, BTN_LEFT_, 0); break;
            case E_RIGHT: ptr_button(s, e.a, e.b, BTN_RIGHT_, 1); ptr_button(s, e.a, e.b, BTN_RIGHT_, 0); break;
            case E_KEY: { if (getenv("SAAROS_WL_DEBUG")) fprintf(stderr, "[wl] key 0x%x kbfocus=%d\n", e.a, kb_focus == s); surf_t *f = kb_focus && top_of(kb_focus) == s ? kb_focus : s; if (kb_focus == s || (kb_focus && top_of(kb_focus) == s)) key_char(f, e.a); break; }
            case E_CLOSE: {
                uint32_t t = now_ms();
                if (s->close_req && t - s->close_ms < 6000) { fprintf(stderr, "[wl] second close within 6 s: disconnecting '%s'\n", s->title); kill_client_slot(s); goto next; }
                s->close_req = 1; s->close_ms = t; if (s->tres) xdg_toplevel_send_close(s->tres);
                notify_post("System", "Closing", "Click close again to force quit if it does not respond."); break; }
            }
        }
        next:;
    }
}
static void frame_callbacks(void) {
    uint32_t t = now_ms();
    for (int i = 0; i < MAXS; i++) {
        surf_t *s = S[i]; if (!s) continue;
        if (s->last_frame && t - s->last_frame < 16) continue;
        int any = 0; fcb_t *f, *n;
        wl_list_for_each_safe(f, n, &s->fcbs, link) if (f->queued) { wl_callback_send_done(f->res, t); wl_resource_destroy(f->res); any = 1; }
        if (any) s->last_frame = t;
    }
}

/* ---------- start-up ---------- */
static int build_keymap(void) {
    xctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS); if (!xctx) return -1;
    struct xkb_rule_names rn = { NULL, NULL, "us", NULL, NULL };
    xmap = xkb_keymap_new_from_names(xctx, &rn, XKB_KEYMAP_COMPILE_NO_FLAGS); if (!xmap) return -1;
    xkb_keycode_t lo = xkb_keymap_min_keycode(xmap), hi = xkb_keymap_max_keycode(xmap);
    for (xkb_keycode_t k = lo; k <= hi; k++) for (int lvl = 0; lvl < 2; lvl++) {
        const xkb_keysym_t *sy; int n = xkb_keymap_key_get_syms_by_level(xmap, k, 0, (xkb_level_index_t)lvl, &sy);
        if (n >= 1) { uint32_t u = xkb_keysym_to_utf32(sy[0]); if (u >= 32 && u < 127 && !kc_of[u]) { kc_of[u] = (int)k; sh_of[u] = lvl; } }
    }
    kc_ret = (int)xkb_keymap_key_by_name(xmap, "RTRN"); kc_bks = (int)xkb_keymap_key_by_name(xmap, "BKSP"); kc_tab = (int)xkb_keymap_key_by_name(xmap, "TAB"); kc_esc = (int)xkb_keymap_key_by_name(xmap, "ESC");
    kc_left = (int)xkb_keymap_key_by_name(xmap, "LEFT"); kc_right = (int)xkb_keymap_key_by_name(xmap, "RGHT"); kc_up = (int)xkb_keymap_key_by_name(xmap, "UP"); kc_down = (int)xkb_keymap_key_by_name(xmap, "DOWN");
    kc_del = (int)xkb_keymap_key_by_name(xmap, "DELE"); kc_lctl = (int)xkb_keymap_key_by_name(xmap, "LCTL"); kc_lsh = (int)xkb_keymap_key_by_name(xmap, "LFSH");
    kc_home = (int)xkb_keymap_key_by_name(xmap, "HOME"); kc_end = (int)xkb_keymap_key_by_name(xmap, "END"); kc_pgup = (int)xkb_keymap_key_by_name(xmap, "PGUP"); kc_pgdn = (int)xkb_keymap_key_by_name(xmap, "PGDN");
    for (int i = 0; i < 12; i++) { char nm[8]; snprintf(nm, sizeof nm, "FK%02d", i + 1); kc_fn[i] = (int)xkb_keymap_key_by_name(xmap, nm); }
    mod_shift = 1u << xkb_keymap_mod_get_index(xmap, XKB_MOD_NAME_SHIFT); mod_ctrl = 1u << xkb_keymap_mod_get_index(xmap, XKB_MOD_NAME_CTRL);
    char *txt = xkb_keymap_get_as_string(xmap, XKB_KEYMAP_FORMAT_TEXT_V1); if (!txt) return -1;
    keymap_size = (uint32_t)strlen(txt) + 1; keymap_fd = memfd_create("saaros-keymap", MFD_CLOEXEC);
    if (keymap_fd < 0 || ftruncate(keymap_fd, keymap_size)) { free(txt); return -1; }
    void *m = mmap(NULL, keymap_size, PROT_READ | PROT_WRITE, MAP_SHARED, keymap_fd, 0); if (m == MAP_FAILED) { free(txt); return -1; }
    memcpy(m, txt, keymap_size); munmap(m, keymap_size); free(txt);
    return 0;
}
extern int hw_control(uint32_t op, uint32_t arg);
static void wl_start(void) {
    inited = 1;
    const char *off = getenv("SAAROS_WAYLAND"); if (off && !strcmp(off, "0")) { failed = 1; return; }
    if (build_keymap()) { fprintf(stderr, "[wl] keymap failed (xkb-data missing?), Wayland apps disabled\n"); failed = 1; return; }
    const char *xr = getenv("XDG_RUNTIME_DIR"); char dir[96];
    if (!xr || !*xr) { snprintf(dir, sizeof dir, "/run/saaros/xdg"); mkdir("/run/saaros", 0755); if (mkdir(dir, 0700) && errno != EEXIST) snprintf(dir, sizeof dir, "/tmp/saaros-xdg-%d", (int)getuid()); mkdir(dir, 0700); setenv("XDG_RUNTIME_DIR", dir, 1); }
    int w = hw_control(11, 0), h = hw_control(12, 0); if (w > 0 && h > 0) { out_w = w; out_h = h; }
    dpy = wl_display_create(); if (!dpy) { failed = 1; return; }
    const char *want = getenv("SAAROS_WAYLAND_SOCKET"); snprintf(sockname, sizeof sockname, "%s", want && *want ? want : "wayland-0");
    if (wl_display_add_socket(dpy, sockname)) { const char *a = wl_display_add_socket_auto(dpy); if (!a) { fprintf(stderr, "[wl] cannot create a socket in %s: %s\n", getenv("XDG_RUNTIME_DIR"), strerror(errno)); wl_display_destroy(dpy); dpy = NULL; failed = 1; return; } snprintf(sockname, sizeof sockname, "%s", a); }
    loop = wl_display_get_event_loop(dpy);
    wl_global_create(dpy, &wl_compositor_interface, 4, NULL, bind_comp);
    wl_global_create(dpy, &wl_subcompositor_interface, 1, NULL, bind_subc);
    wl_global_create(dpy, &wl_shm_interface, 1, NULL, bind_shm);
    wl_global_create(dpy, &xdg_wm_base_interface, 5, NULL, bind_wm);
    wl_global_create(dpy, &zxdg_decoration_manager_v1_interface, 1, NULL, bind_dm);
    wl_global_create(dpy, &wl_output_interface, 3, NULL, bind_out);
    wl_global_create(dpy, &wl_seat_interface, 7, NULL, bind_seat);
    wl_global_create(dpy, &wl_data_device_manager_interface, 3, NULL, bind_ddm);
    setenv("WAYLAND_DISPLAY", sockname, 1);
    fprintf(stderr, "[wl] Wayland server ready: %s/%s (%dx%d)\n", getenv("XDG_RUNTIME_DIR"), sockname, out_w, out_h);
}
int wlhost_active(void) { return inited && !failed && dpy != NULL; }
int wlhost_pump(void) {
    if (!inited) { if (!gui_active()) return 0; wl_start(); }
    if (failed || !dpy) return 0;
    for (int i = 0; i < nkids; i++) { int st; if (waitpid(kids[i], &st, WNOHANG) > 0) { fprintf(stderr, "[wl] client pid %d ended (status %d)\n", (int)kids[i], st); kids[i] = kids[--nkids]; i--; } }
    wl_event_loop_dispatch(loop, 0);
    drain_input();
    frame_callbacks();
    wl_display_flush_clients(dpy);
    return 1;
}
/* Start a Wayland client of this desktop. what = "office" -> /usr/local/bin/saaros-office-embedded (or $SAAROS_OFFICE_EMBED), or an absolute path to any program.
 * Returns 0 when started, -1 when the server is not running or the program is missing (caller falls back to the old kiosk hand-off). */
int wlhost_launch(const char *what) {
    if (!wlhost_active() || nkids >= 8) return -1;
    const char *path = what;
    if (!strcmp(what, "office")) { path = getenv("SAAROS_OFFICE_EMBED"); if (!path) path = "/usr/local/bin/saaros-office-embedded"; }
    if (!strcmp(what, "brave")) { path = getenv("SAAROS_BRAVE_EMBED"); if (!path) path = "/usr/local/bin/saaros-brave-embedded"; }
    const char *arg = NULL;
    if (!strncmp(what, "fp:", 3)) {                                  /* installed Flatpak app: id must be reverse-DNS, nothing else */
        arg = what + 3; size_t n = strlen(arg); int dots = 0; if (n < 5 || n > 100) return -1;
        for (size_t i = 0; i < n; i++) { char c = arg[i]; if (c == '.') dots++; else if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return -1; }
        if (dots < 2 || arg[0] == '.' || arg[n - 1] == '.') return -1;
        path = getenv("SAAROS_FLATPAK_RUN"); if (!path) path = "/usr/local/bin/saaros-flatpak-run";
    }
    if (path[0] != '/' || access(path, X_OK)) return -1;
    pid_t p = fork(); if (p < 0) return -1;
    if (p == 0) {
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        struct sigaction dfl; memset(&dfl, 0, sizeof dfl); dfl.sa_handler = SIG_DFL; sigemptyset(&dfl.sa_mask);
        for (int sg = 1; sg < 32; sg++) if (sg != SIGKILL && sg != SIGSTOP) sigaction(sg, &dfl, NULL);
        sigset_t all; sigemptyset(&all); sigprocmask(SIG_SETMASK, &all, NULL);
        alarm(0);
        close_range(3, ~0U, 0);
        setsid(); if (arg) execl(path, path, arg, (char *)NULL); else execl(path, path, (char *)NULL); _exit(127);
    }
    kids[nkids++] = p; return 0;
}
#endif
