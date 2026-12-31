#include "kernel.h"
#include "theme_engine.h"
#include "proc.h"
#include "ctxmenu.h"
#include "system.h"
#include "theme.h"
#include "launcher_search.h"

/* ---- SaarOS "Ember" theme: near-black neutrals + ONE accent colour that follows the wallpaper ---- */
#define C_SURFACE   T_SURFACE
#define C_TITLEBAR  T_SURFACE2
#define C_TILE      T_TILE
#define C_TILE_HOV  T_TILE_HOV
#define C_TRACK     T_TILE
#define C_TEXT      T_TEXT
#define C_MUTED     T_MUTED
#define C_ACCENT    th_acc                 /* runtime: derived from the wallpaper (derive_accent) */
#define C_ACCENT2   th_acc2                /* lighter variant for gradients and highlights */
#define C_ON_ACC    th_on                  /* readable text colour on top of the accent */
#define C_TEAL      T_SUCCESS
#define C_DANGER    T_ERROR
#define C_WARN      T_WARNING
#define C_WHITE     RGB(0xFF, 0xFF, 0xFF)
#define TITLE_H     GUI_TITLE_H
#define RADIUS      T_R_WIN
#define NAPP        4                /* v8.14: up to four native apps run at once, each in its own process and window slot */
#define APP0        2                /* first window slot used by user-mode apps */
#define NWIN        (APP0 + NAPP)
static int scr_w, scr_h;           /* set from the framebuffer in gui_begin: the desktop adapts to any mode */
#define SCR_W       scr_w
#define SCR_H       scr_h
#define DOCK_H      64
#define DOCK_Y      (SCR_H - 12 - DOCK_H)
#define TILE        44

typedef struct {
    int x, y, w, h; char title[32]; int kind; bool open;
    uint32_t *canvas; int cw, ch;    /* app windows: pixels the app draws into */
    int desk;                        /* virtual desktop this window lives on */
    int rx, ry, rw, rh; bool snapped;   /* geometry to restore after a snap/maximize */
} win_t;

static win_t wins[NWIN];
static int order[NWIN];              /* order[0] = bottom ... order[NWIN-1] = top (focused) */
static int drag = -1, drag_dx, drag_dy;
static bool active, restart_req, prev_down, prev_right;
static const char *pending_launch;
static char pending_arg[32];
typedef struct { const char *name; char arg[32]; int pid; int rep_x, rep_y; } appslot_t;
static appslot_t apps[NAPP];
static void app_slot_destroy(int s);
static int app_down_slot = -1;
static int cur_slot(void) { proc_t *p = proc_cur(); return (p && p->native) ? p->slot : 0; }
static int slot_by_name(const char *n) { for (int i = 0; i < NAPP; i++) if (apps[i].name && !strcmp(apps[i].name, n)) return i; return -1; }
static int slot_free(void) { for (int i = 0; i < NAPP; i++) if (!apps[i].name && !wins[APP0 + i].open) return i; return -1; }
static bool any_app_open(void) { for (int i = 0; i < NAPP; i++) if (wins[APP0 + i].open || apps[i].name) return true; return false; }
const char *gui_running_app(void) { int s = cur_slot(); return apps[s].name ? apps[s].name : "system"; }
const char *gui_launch_arg(void) { return apps[cur_slot()].arg; }
bool gui_launch_request(const char *app, const char *arg) {
    static const char *const ok[] = { "notepad", "calc", "settings", "files", "taskmgr", "games" };
    for (unsigned i = 0; i < 6; i++) if (!strcmp(app, ok[i])) {
        pending_launch = ok[i];
        size_t n = strlen(arg); if (n > 31) n = 31;
        memset(pending_arg, 0, 32); memcpy(pending_arg, arg, n);
        return true;
    }
    return false;
}
static int last_rx, last_ry;
static uint32_t *wall, *wall_blur, *wall_tmp;   /* wallpaper, its frosted copy (glass panels sample it), scratch for blurring */
static uint32_t wall_frames;
uint32_t th_acc = RGB(0x8B, 0x9C, 0xFF), th_acc2 = RGB(0xB4, 0xC0, 0xFF), th_on = RGB(0x12, 0x12, 0x18);

/* Adaptive context menu: desktop target only. File/folder/app/window actions wait for a real File Manager + object model.
 * Which actions show and in what order is decided by ctxmenu.c from the action table below (declarative, stable IDs). */
static bool context_open;
static int context_x, context_y, context_selected;
static int ctx_items[CTX_MAX_ITEMS], ctx_count, ctx_mx, ctx_my;   /* ctx_mx/my: pointer at last draw, so hover only steals selection when the mouse really moves */
#define CTX_W 204
#define CTX_ROW 34
#define CTX_H (CTX_ROW * ctx_count + 16)

#define EVQ 32
static gui_event_t evq[NAPP][EVQ];
static int ev_head[NAPP], ev_tail[NAPP];

static void push_event_to(int s, int type, int a, int b, int c) {
    if (s < 0 || s >= NAPP) return;
    int n = (ev_head[s] + 1) % EVQ;
    if (type == EV_MOUSE_MOVE && ev_head[s] != ev_tail[s]) {          /* coalesce hover moves so they can never crowd out keys and clicks */
        int last = (ev_head[s] + EVQ - 1) % EVQ;
        if (evq[s][last].type == EV_MOUSE_MOVE) { evq[s][last] = (gui_event_t){ type, a, b, c }; proc_wake(&apps[s]); return; }
    }
    if (n == ev_tail[s]) return;
    evq[s][ev_head[s]] = (gui_event_t){ type, a, b, c };
    ev_head[s] = n;
    proc_wake(&apps[s]);                                              /* a native app blocked in GET_EVENT runs again */
}
static bool pop_event_from(int s, gui_event_t *e) {
    if (ev_head[s] == ev_tail[s]) return false;
    *e = evq[s][ev_tail[s]]; ev_tail[s] = (ev_tail[s] + 1) % EVQ;
    return true;
}

static const char *cursor_art[18] = {
    "#           ", "##          ", "#.#         ", "#..#        ", "#...#       ", "#....#      ",
    "#.....#     ", "#......#    ", "#.......#   ", "#........#  ", "#.........# ", "#......#####",
    "#...#..#    ", "#..# #..#   ", "#.#  #..#   ", "##    #..#  ", "#     #..#  ", "       ##   "
};

static void raise_win(int id) {
    int pos = 0;
    while (order[pos] != id) pos++;
    for (; pos < NWIN - 1; pos++) order[pos] = order[pos + 1];
    order[NWIN - 1] = id;
}
static bool inside(int px, int py, int x, int y, int w, int h) { return px >= x && px < x + w && py >= y && py < y + h; }

/* ---------------- virtual desktops ---------------- */
#define NDESK 4
static int cur_desk, snap_win = -1;
static bool visible(int id) { return wins[id].open && wins[id].desk == cur_desk; }
static void app_bring(int s) { wins[APP0 + s].desk = cur_desk; raise_win(APP0 + s); }
static int top_visible(void) { for (int k = NWIN - 1; k >= 0; k--) if (visible(order[k])) return order[k]; return -1; }
static void switch_desk(int d) { if (d < 0) d = 0; if (d >= NDESK) d = NDESK - 1; cur_desk = d; snap_win = -1; drag = -1; }
void gui_open_window(int id) { wins[id].open = true; wins[id].desk = cur_desk; raise_win(id); }
static int pill_x(int i) { return SCR_W / 2 - (NDESK * 26) / 2 + i * 26; }

/* ---------------- wallpaper (rendered once) ---------------- */
static uint32_t lerp(uint32_t a, uint32_t b, int u) {          /* u = 0..1024 */
    int r = (int)((a >> 16) & 255) + ((int)((b >> 16) & 255) - (int)((a >> 16) & 255)) * u / 1024;
    int g = (int)((a >> 8) & 255)  + ((int)((b >> 8) & 255)  - (int)((a >> 8) & 255))  * u / 1024;
    int bl = (int)(a & 255)        + ((int)(b & 255)         - (int)(a & 255))         * u / 1024;
    return RGB(r, g, bl);
}
static void blob(uint32_t *px, int cx, int cy, int R, uint32_t color, int maxa) {
    for (int y = cy - R; y <= cy + R; y++) {
        if (y < 0 || y >= SCR_H) continue;
        for (int x = cx - R; x <= cx + R; x++) {
            if (x < 0 || x >= SCR_W) continue;
            int dx = x - cx, dy = y - cy, d2 = dx * dx + dy * dy;
            if (d2 >= R * R) continue;
            int t = (R * R - d2) * 256 / (R * R);               /* 0..256, 1 at the centre */
            int a = maxa * (t * t >> 8) / 256;
            px[y * SCR_W + x] = gfx_blend(px[y * SCR_W + x], color, (uint32_t)a);
        }
    }
}
static void aurora(uint32_t *px) {                              /* built-in procedural wallpaper */
    for (int y = 0; y < SCR_H; y++)
        for (int x = 0; x < SCR_W; x++) {
            int t = ((x * 1024) / SCR_W + (y * 1024) / SCR_H) / 2;   /* diagonal 0..1024 */
            px[y * SCR_W + x] = t < 512 ? lerp(RGB(0x0A, 0x0E, 0x24), RGB(0x1E, 0x16, 0x4E), t * 2)
                                        : lerp(RGB(0x1E, 0x16, 0x4E), RGB(0x4A, 0x1D, 0x70), (t - 512) * 2);
        }
    blob(px, SCR_W * 130 / 800, SCR_H * 110 / 600, SCR_H * 330 / 600, RGB(0x3B, 0x82, 0xF6), 90);
    blob(px, SCR_W * 690 / 800, SCR_H * 150 / 600, SCR_H * 300 / 600, RGB(0xA8, 0x55, 0xF7), 85);
    blob(px, SCR_W * 540 / 800, SCR_H * 500 / 600, SCR_H * 360 / 600, RGB(0xEC, 0x48, 0x99), 70);
    blob(px, SCR_W * 170 / 800, SCR_H * 540 / 600, SCR_H * 260 / 600, RGB(0x14, 0xB8, 0xA6), 60);
}
/* The accent is the dominant HUE of the wallpaper: vivid pixels vote (weight = saturation^2 x brightness) into 12 hue buckets,
 * the winning bucket is averaged and normalised to a bright, readable colour. (Averaging all pixels would turn blue + yellow
 * into mud green.) A grey wallpaper keeps the default periwinkle. */
static void derive_accent(void) { theme_analyze(wall, SCR_W, SCR_H); theme_rebuild(); }      /* OKLCH theme engine (src/theme_engine.c) */
int gui_accent(int which) { return (int)theme_token(which); }                              /* 0 acc, 1 text on acc, 2 light acc, 3.. harmony + surface tokens (theme_engine.h), 14 = generation */
void gui_theme_apply(void) { if (active) gui_mark_dirty(); }                               /* palette changed without a new wallpaper: just repaint */

/* legibility: soft vignette + a darker band behind the top bar and the dock */
static void post_wall(void) {
    /* same maths as before, but the per-column / per-row terms and the vignette curve are looked up instead of divided per pixel */
    static int cdx[4096]; static uint8_t vtab[512]; static bool vinit;
    if (!vinit) { for (int i = 0; i < 512; i++) vtab[i] = (uint8_t)(i > 70 ? (i - 70) * 90 / 130 : 0); vinit = true; }
    if (SCR_W > 4096) return;
    for (int x = 0; x < SCR_W; x++) { int dx = x - SCR_W / 2; cdx[x] = dx * dx * 100 / (SCR_W * SCR_W / 4); }
    for (int y = 0; y < SCR_H; y++) {
        int top = y < 130 ? (130 - y) * 150 / 130 : 0;
        int bot = y > SCR_H - 170 ? (y - (SCR_H - 170)) * 140 / 170 : 0;
        int dy = y - SCR_H / 2;
        int cdy = dy * dy * 100 / (SCR_H * SCR_H / 4), tb = top + bot;
        uint32_t *row = wall + (uint32_t)y * (uint32_t)SCR_W;
        for (int x = 0; x < SCR_W; x++) {
            int d2 = cdx[x] + cdy;
            int a = tb + vtab[d2 > 511 ? 511 : d2];
            if (a <= 0) continue;
            uint32_t ia = 255 - (uint32_t)(a > 200 ? 200 : a), c = row[x];       /* blend with black */
            uint32_t r = ((c >> 16) & 255) * ia, g = ((c >> 8) & 255) * ia, b2 = (c & 255) * ia;
            row[x] = (DIV255(r) << 16) | (DIV255(g) << 8) | DIV255(b2);
        }
    }
}
static void build_blur(void) {                                  /* two H+V box passes ~ gaussian; glass panels sample this */
    if (!wall_blur || !wall_tmp) return;
    gfx_box_blur(wall, wall_tmp, SCR_W, SCR_H, 9, false);
    gfx_box_blur(wall_tmp, wall_blur, SCR_W, SCR_H, 9, true);
    gfx_box_blur(wall_blur, wall_tmp, SCR_W, SCR_H, 9, false);
    gfx_box_blur(wall_tmp, wall_blur, SCR_W, SCR_H, 9, true);
}
/* draw the selected wallpaper (embedded JPEG or Aurora) into the wall buffer, then derive the theme from it */
static void render_wall(void) {
    if (!wallpaper_render(wallpaper_current(), wall, SCR_W, SCR_H)) aurora(wall);
    derive_accent();
    uint64_t t0 = perf_tsc();
    post_wall();
    uint64_t t1 = perf_tsc();
    build_blur();
    perf_add(PERF_POST, t1 - t0);
    perf_add(PERF_BLUR, perf_tsc() - t1);
}
static bool build_wallpaper(void) {
    wall_frames = (SCR_W * SCR_H * 4 + 4095) / 4096;
    wall = (uint32_t *)(uintptr_t)pmm_alloc_contiguous(wall_frames);
    if (!wall) return false;
    wall_blur = (uint32_t *)(uintptr_t)pmm_alloc_contiguous(wall_frames);      /* optional: without it panels fall back to plain translucency */
    wall_tmp  = (uint32_t *)(uintptr_t)pmm_alloc_contiguous(wall_frames);
    if (!wall_blur || !wall_tmp) {
        if (wall_blur) for (uint32_t i = 0; i < wall_frames; i++) pmm_free_frame((uint32_t)(uintptr_t)wall_blur + i * 4096);
        if (wall_tmp)  for (uint32_t i = 0; i < wall_frames; i++) pmm_free_frame((uint32_t)(uintptr_t)wall_tmp + i * 4096);
        wall_blur = wall_tmp = NULL;
    }
    theme_load();
    wallpaper_load_saved();
    render_wall();
    return true;
}
void gui_wallpaper_apply(void) { if (active && wall) { render_wall(); gui_mark_dirty(); } }

/* Glass appearance: darken only as much as needed so light text stays readable on bright wallpapers. base = alpha used on dark ones; floor = luma of the tint colour. */
static int glass_alpha(int x, int y, int w, int h, int base, int floor) {
    int m = gfx_mean_luma(x, y, w, h), a = m > 70 ? (m - 70) * 255 / (m - floor) : 0;
    return a > base ? a : base;
}
/* a frosted-glass panel: blurred wallpaper + dark tint + hairline border */
static void glass(int x, int y, int w, int h, int r, uint32_t tint, int tint_a, int border_a) {
    if (theme_glass()) {   /* crystal clear: no blur, faint tint over whatever is already behind */
        gfx_rrect(x, y, w, h, r, RGB(0, 0, 0), glass_alpha(x, y, w, h, 56, 0), CORNER_ALL);
        gfx_rrect(x, y, w, h / 2, r, C_WHITE, 12, CORNER_TL | CORNER_TR);
        gfx_rrect_ring(x, y, w, h, r, 1, C_WHITE, 110);
        return;
    }
    if (wall_blur) gfx_glass(x, y, w, h, r, wall_blur, tint, tint_a);
    else gfx_rrect(x, y, w, h, r, tint, tint_a + 60 > 255 ? 255 : tint_a + 60, CORNER_ALL);
    if (border_a > 0) gfx_rrect_ring(x, y, w, h, r, 1, C_WHITE, border_a);
}
#define GLASS_TINT (theme_light() ? RGB(0xF4, 0xF4, 0xFA) : RGB(0x0A, 0x0B, 0x11))   /* frosted glass follows the Dark/Light appearance */
void gui_glass(int x, int y, int w, int h, int r, uint32_t tint, int tint_a, int border_a) { glass(x, y, w, h, r, tint, tint_a, border_a); }
void gui_request_restart(void) { restart_req = true; }
#ifdef HOSTED
extern int host_launch_external(const char *what);          /* hosted/host.c: leaves a request for the session script */
extern const uint32_t icon_brave[];                        /* hosted/icon_brave.c: official Brave logo, 44x44 */
static void office_launch(void) { if (host_launch_external("office") == 0) restart_req = true; }
static void brave_launch(void) { if (host_launch_external("brave") == 0) restart_req = true; }
void store_ui_open(void);
static void store_launch(void) { store_ui_open(); }
void hexo_ui_open(void);
static void hexo_launch(void) { hexo_ui_open(); }
static const uint32_t *brave_img(void) { return icon_brave; }
int host_store_count(void); const char *host_store_name(int); int host_store_state(int); int host_store_action(int);   /* the desktop exits; LibreOffice runs full screen; the desktop comes back afterwards */
#else
static void office_launch(void) { }
static void brave_launch(void) { }
static void store_launch(void) { }
static void hexo_launch(void) { }
static const uint32_t *brave_img(void) { return NULL; }
#endif

/* ---------------- dock ---------------- */
enum { I_POWER, I_SYSTEM, I_ABOUT, I_NOTEPAD, I_CALC, I_SETTINGS, I_FILES, I_TRASH, I_OFFICE, I_BRAVE, I_STORE, I_HEXO, I_SEP };
typedef struct { int kind; int action; const char *label; int x; } ditem_t;   /* action: 0/1 window, 10/11 app, -1 restart */
static ditem_t dock[] = {
    { I_SYSTEM, 0, "System", 0 }, { I_ABOUT, 1, "About", 0 }, { I_SEP, 0, NULL, 0 },
    { I_FILES, 13, "Files", 0 }, { I_NOTEPAD, 10, "Notepad", 0 }, { I_CALC, 11, "Calculator", 0 }, { I_SETTINGS, 12, "Settings", 0 },
#ifdef HOSTED
    { I_OFFICE, 15, "Office", 0 }, { I_BRAVE, 16, "Brave", 0 }, { I_STORE, 17, "Store", 0 }, { I_HEXO, 18, "HexoShield", 0 },
#endif
    { I_SEP, 0, NULL, 0 }, { I_TRASH, 14, "Trash", 0 },
};
#define NDOCK (int)(sizeof(dock) / sizeof(dock[0]))
static int dock_x, dock_w;
static const char *app_for(int action) { return action == 10 ? "notepad" : action == 12 ? "settings" : action == 13 || action == 14 ? "files" : action == 19 ? "taskmgr" : action == 20 ? "games" : "calc"; }
static const char *arg_for(int action) { return action == 14 ? "@trash" : ""; }

static void layout_dock(void) {
    int x = 12;
    for (int i = 0; i < NDOCK; i++) { dock[i].x = x; x += (dock[i].kind == I_SEP ? 2 + 8 : TILE + 8); }
    dock_w = x - 8 + 12;
    dock_x = (SCR_W - dock_w) / 2;
}
static bool dock_item_running(const ditem_t *d) {
    if (d->kind == I_POWER || d->kind == I_SEP) return false;
    if (d->action < 2) return wins[d->action].open;
    if (d->action == 14 || d->action == 15 || d->action == 16 || d->action == 17 || d->action == 18) return false;    /* the Trash tile is a shortcut into Files; Files owns the running dot */
    return slot_by_name(app_for(d->action)) >= 0;
}
static bool dock_item_top(const ditem_t *d) {
    return dock_item_running(d) && order[NWIN - 1] == (d->action < 2 ? d->action : APP0 + slot_by_name(app_for(d->action)));
}

static uint32_t tile_col(uint32_t top, uint32_t bot, int yoff) { return gfx_blend(top, bot, (uint32_t)(yoff * 255 / (TILE - 1))); }
static void draw_icon(const ditem_t *d, int x, int y, bool hover) {
    const uint32_t *img = d->kind == I_FILES ? icon_files : d->kind == I_NOTEPAD ? icon_notepad : d->kind == I_CALC ? icon_calc : d->kind == I_SETTINGS ? icon_settings
                        : d->kind == I_TRASH ? icon_trash : d->kind == I_POWER ? icon_power : d->kind == I_SYSTEM ? icon_system : d->kind == I_ABOUT ? icon_about : d->kind == I_BRAVE ? brave_img() : NULL;
    if (img) {
        gfx_blit_argb(x, y, TILE, TILE, img);
        if (d->kind == I_TRASH && trash_count()) gfx_rrect(x + 30, y + 2, 12, 12, 6, th_acc, 255, CORNER_ALL);   /* "has items" dot */
        if (hover) gfx_rrect(x, y, TILE, TILE, 13, C_WHITE, 28, CORNER_ALL);
        return;
    }               /* artwork icons (assets/icons); the rest are still drawn from code */
    uint32_t t0, t1;
    switch (d->kind) {
    case I_POWER:    t0 = RGB(0xFF, 0x7A, 0x85); t1 = RGB(0xCF, 0x2C, 0x42); break;
    case I_SYSTEM:   t0 = RGB(0x3A, 0xDB, 0xC8); t1 = RGB(0x0C, 0x86, 0x8E); break;
    case I_ABOUT:    t0 = RGB(0x86, 0x9C, 0xFF); t1 = RGB(0x40, 0x4F, 0xC9); break;
    case I_NOTEPAD:  t0 = RGB(0xFF, 0xCB, 0x6B); t1 = RGB(0xEE, 0x83, 0x1F); break;
    case I_CALC:     t0 = RGB(0x4E, 0x50, 0x62); t1 = RGB(0x22, 0x23, 0x2D); break;
    case I_FILES:    t0 = RGB(0x5E, 0xC8, 0xFF); t1 = RGB(0x2A, 0x6F, 0xD6); break;
    case I_TRASH:    t0 = RGB(0x6A, 0x6D, 0x84); t1 = RGB(0x34, 0x36, 0x48); break;
    case I_OFFICE:   t0 = RGB(0x6C, 0xA8, 0xFF); t1 = RGB(0x2A, 0x52, 0xC9); break;
    case I_STORE:    t0 = RGB(0xFF, 0x8F, 0xC6); t1 = RGB(0xB8, 0x2A, 0x86); break;
    case I_HEXO:     t0 = RGB(0x3A, 0x45, 0x52); t1 = RGB(0x12, 0x17, 0x1D); break;
    default:         t0 = RGB(0x9A, 0x9E, 0xB6); t1 = RGB(0x56, 0x59, 0x70); break;
    }
    gfx_rrect_grad(x, y, TILE, TILE, 13, t0, t1, 255, CORNER_ALL);
    switch (d->kind) {
    case I_POWER:
        gfx_rrect_ring(x + 11, y + 12, 22, 22, 11, 3, C_WHITE, 255);
        gfx_rrect_grad(x + 18, y + 8, 8, 12, 0, tile_col(t0, t1, 8), tile_col(t0, t1, 20), 255, CORNER_ALL);   /* gap in the ring */
        gfx_rrect(x + 20, y + 9, 4, 14, 2, C_WHITE, 255, CORNER_ALL);
        break;
    case I_SYSTEM:
        gfx_rrect(x + 10, y + 23, 6, 11, 2, C_WHITE, 200, CORNER_ALL);
        gfx_rrect(x + 19, y + 10, 6, 24, 2, C_WHITE, 255, CORNER_ALL);
        gfx_rrect(x + 28, y + 17, 6, 17, 2, C_WHITE, 160, CORNER_ALL);
        break;
    case I_ABOUT:
        gfx_rrect(x + 19, y + 9, 6, 6, 3, C_WHITE, 255, CORNER_ALL);
        gfx_rrect(x + 19, y + 18, 6, 16, 3, C_WHITE, 255, CORNER_ALL);
        break;
    case I_NOTEPAD:
        gfx_rrect(x + 12, y + 8, 20, 28, 4, RGB(0xFC, 0xFC, 0xFF), 255, CORNER_ALL);
        gfx_rrect(x + 12, y + 8, 20, 6, 4, th_acc, 255, CORNER_TL | CORNER_TR);
        gfx_rrect(x + 16, y + 19, 12, 2, 1, RGB(0xC4, 0xC8, 0xD8), 255, CORNER_ALL);
        gfx_rrect(x + 16, y + 24, 12, 2, 1, RGB(0xC4, 0xC8, 0xD8), 255, CORNER_ALL);
        gfx_rrect(x + 16, y + 29, 7, 2, 1, RGB(0xC4, 0xC8, 0xD8), 255, CORNER_ALL);
        break;
    case I_STORE:                                         /* apps grid: four tiles, one in the accent colour */
        gfx_rrect(x + 9,  y + 9,  11, 11, 3, C_WHITE, 255, CORNER_ALL);
        gfx_rrect(x + 24, y + 9,  11, 11, 3, C_WHITE, 255, CORNER_ALL);
        gfx_rrect(x + 9,  y + 24, 11, 11, 3, C_WHITE, 255, CORNER_ALL);
        gfx_rrect(x + 24, y + 24, 11, 11, 3, RGB(0x5B, 0x14, 0x45), 255, CORNER_ALL);
        break;
    case I_HEXO: {                                        /* HexoShield: amber shield outline with a green check */
        static const int sx[6] = { 22, 34, 32, 22, 12, 10 }, sy[6] = { 7, 12, 25, 38, 25, 12 };
        for (int k = 0; k < 6; k++) { int j = (k + 1) % 6; gfx_line(x + sx[k], y + sy[k], x + sx[j], y + sy[j], RGB(0xD9, 0xA4, 0x41), 255); gfx_line(x + sx[k] + 1, y + sy[k], x + sx[j] + 1, y + sy[j], RGB(0xD9, 0xA4, 0x41), 255); gfx_line(x + sx[k], y + sy[k] + 1, x + sx[j], y + sy[j] + 1, RGB(0xD9, 0xA4, 0x41), 255); }
        gfx_line(x + 16, y + 22, x + 20, y + 27, RGB(0x55, 0xC5, 0x8A), 255); gfx_line(x + 16, y + 23, x + 20, y + 28, RGB(0x55, 0xC5, 0x8A), 255);
        gfx_line(x + 20, y + 27, x + 28, y + 17, RGB(0x55, 0xC5, 0x8A), 255); gfx_line(x + 20, y + 28, x + 28, y + 18, RGB(0x55, 0xC5, 0x8A), 255);
        break; }
    case I_OFFICE:                                        /* a page with a heading and text lines: documents, sheets, slides */
        gfx_rrect(x + 11, y + 7, 22, 30, 4, RGB(0xFC, 0xFC, 0xFF), 255, CORNER_ALL);
        gfx_rrect(x + 15, y + 12, 14, 4, 2, RGB(0x2A, 0x52, 0xC9), 255, CORNER_ALL);
        gfx_rrect(x + 15, y + 20, 14, 2, 1, RGB(0xC4, 0xC8, 0xD8), 255, CORNER_ALL);
        gfx_rrect(x + 15, y + 25, 14, 2, 1, RGB(0xC4, 0xC8, 0xD8), 255, CORNER_ALL);
        gfx_rrect(x + 15, y + 30, 9, 2, 1, RGB(0xC4, 0xC8, 0xD8), 255, CORNER_ALL);
        break;
    case I_CALC:
        gfx_rrect(x + 10, y + 9, 24, 9, 3, th_acc2, 255, CORNER_ALL);
        for (int j = 0; j < 2; j++)
            for (int i = 0; i < 3; i++) gfx_rrect(x + 10 + i * 9, y + 22 + j * 8, 6, 5, 2, i == 2 ? th_acc : C_WHITE, i == 2 ? 255 : 215, CORNER_ALL);
        break;
    case I_FILES:                                         /* folder */
        gfx_rrect(x + 8, y + 12, 15, 8, 3, RGB(0xFF, 0xE0, 0x9A), 255, CORNER_TL | CORNER_TR);
        gfx_rrect(x + 8, y + 16, 28, 20, 4, RGB(0xFF, 0xD0, 0x6B), 255, CORNER_ALL);
        gfx_rrect(x + 8, y + 21, 28, 15, 4, RGB(0xFF, 0xE8, 0xB0), 255, CORNER_ALL);
        break;
    case I_TRASH:                                         /* bin: lid, handle, body; a few items when it holds something */
        gfx_rrect(x + 10, y + 12, 24, 3, 1, C_WHITE, 255, CORNER_ALL);
        gfx_rrect(x + 18, y + 8, 8, 5, 2, C_WHITE, 255, CORNER_ALL);
        gfx_rrect(x + 12, y + 17, 20, 20, 4, C_WHITE, trash_count() ? 255 : 200, CORNER_ALL);
        gfx_rrect(x + 17, y + 21, 2, 12, 1, tile_col(t0, t1, 28), 255, CORNER_ALL);
        gfx_rrect(x + 21, y + 21, 2, 12, 1, tile_col(t0, t1, 28), 255, CORNER_ALL);
        gfx_rrect(x + 25, y + 21, 2, 12, 1, tile_col(t0, t1, 28), 255, CORNER_ALL);
        if (trash_count()) gfx_rrect(x + 28, y + 5, 12, 12, 6, th_acc, 255, CORNER_ALL);   /* "has items" dot */
        break;
    case I_SETTINGS:
        gfx_rrect(x + 11, y + 11, 22, 22, 11, C_WHITE, 255, CORNER_ALL);
        gfx_rrect(x + 19, y + 7, 6, 6, 2, C_WHITE, 255, CORNER_ALL);   gfx_rrect(x + 19, y + 31, 6, 6, 2, C_WHITE, 255, CORNER_ALL);
        gfx_rrect(x + 7, y + 19, 6, 6, 2, C_WHITE, 255, CORNER_ALL);   gfx_rrect(x + 31, y + 19, 6, 6, 2, C_WHITE, 255, CORNER_ALL);
        gfx_rrect(x + 10, y + 10, 6, 6, 2, C_WHITE, 255, CORNER_ALL);  gfx_rrect(x + 28, y + 10, 6, 6, 2, C_WHITE, 255, CORNER_ALL);
        gfx_rrect(x + 10, y + 28, 6, 6, 2, C_WHITE, 255, CORNER_ALL);  gfx_rrect(x + 28, y + 28, 6, 6, 2, C_WHITE, 255, CORNER_ALL);
        gfx_rrect_grad(x + 16, y + 16, 12, 12, 6, tile_col(t0, t1, 16), tile_col(t0, t1, 28), 255, CORNER_ALL);
        break;
    }
    gfx_rrect(x + 1, y + 1, TILE - 2, TILE / 2, 12, C_WHITE, 30, CORNER_TL | CORNER_TR);          /* gloss */
    if (hover) gfx_rrect(x, y, TILE, TILE, 13, C_WHITE, 34, CORNER_ALL);
    gfx_rrect_ring(x, y, TILE, TILE, 13, 1, C_WHITE, 46);
}

static void draw_dock(int mx, int my) {
    layout_dock();
    gfx_shadow(dock_x, DOCK_Y, dock_w, DOCK_H, 26, 10, 24, 150);
    glass(dock_x, DOCK_Y, dock_w, DOCK_H, 26, GLASS_TINT, 150, 44);
    gfx_rrect(dock_x + 14, DOCK_Y + 1, dock_w - 28, 1, 0, C_WHITE, 60, CORNER_ALL);   /* top light edge */
    int hover = -1;
    for (int i = 0; i < NDOCK; i++) {
        const ditem_t *d = &dock[i];
        int x = dock_x + d->x, y = DOCK_Y + (DOCK_H - TILE) / 2;
        if (d->kind == I_SEP) { gfx_rrect(x, y + 8, 2, TILE - 16, 1, C_WHITE, 40, CORNER_ALL); continue; }
        bool hv = inside(mx, my, x, y, TILE, TILE);
        if (hv) hover = i;
        if (hv) gfx_glow(x, y - 4, TILE, TILE, 13, 6, 12, 90, th_acc);
        draw_icon(d, x, y - (hv ? 4 : 0), hv);
        if (dock_item_running(d)) {
            int pw = dock_item_top(d) ? 16 : 5;
            gfx_glow(x + TILE / 2 - pw / 2, DOCK_Y + DOCK_H - 8, pw, 3, 1, 0, 6, 110, th_acc);
            gfx_rrect(x + TILE / 2 - pw / 2, DOCK_Y + DOCK_H - 8, pw, 3, 1, th_acc2, 255, CORNER_ALL);
        }
    }
    if (hover >= 0) {                                                   /* tooltip */
        const char *t = dock[hover].label;
        int tw = gfx_text_width(t, 1) + 24;
        int tx = dock_x + dock[hover].x + TILE / 2 - tw / 2, ty = DOCK_Y - 46;
        gfx_shadow(tx, ty, tw, 28, 10, 4, 10, 120);
        glass(tx, ty, tw, 28, 10, GLASS_TINT, 190, 50);
        gfx_text_aa(tx + 12, ty + 5, t, C_TEXT, 1);
    }
}


/* ---------------- snap layouts ---------------- */
enum { Z_FULL, Z_LEFT, Z_RIGHT, Z_TL, Z_TR, Z_BL, Z_BR };
static void zone_rect(int z, int *x, int *y, int *w, int *h) {
    int ax = 8, ay = 48, aw = SCR_W - 16, ah = DOCK_Y - 8 - 48, hw = aw / 2, hh = ah / 2;
    switch (z) {
    case Z_LEFT:  *x = ax; *y = ay; *w = hw; *h = ah; break;
    case Z_RIGHT: *x = ax + hw; *y = ay; *w = aw - hw; *h = ah; break;
    case Z_TL:    *x = ax; *y = ay; *w = hw; *h = hh; break;
    case Z_TR:    *x = ax + hw; *y = ay; *w = aw - hw; *h = hh; break;
    case Z_BL:    *x = ax; *y = ay + hh; *w = hw; *h = ah - hh; break;
    case Z_BR:    *x = ax + hw; *y = ay + hh; *w = aw - hw; *h = ah - hh; break;
    default:      *x = ax; *y = ay; *w = aw; *h = ah; break;
    }
}
static bool ext_slot[NAPP]; static int ext_req_w[NAPP], ext_req_h[NAPP];   /* external (Wayland) windows: size asked for by snap/maximize, taken by the owner */
static bool is_ext(int id) { return id >= APP0 && id < APP0 + NAPP && ext_slot[id - APP0]; }
static void ext_request(int id, int w, int h) { if (w < 16) w = 16; if (h < 16) h = 16; ext_req_w[id - APP0] = w; ext_req_h[id - APP0] = h; }
static void unsnap(int id) {
    win_t *w = &wins[id];
    if (!w->snapped) return;
    w->x = w->rx; w->y = w->ry;
    if (is_ext(id)) ext_request(id, w->rw, w->rh - TITLE_H);              /* the client re-draws at its old size */
    if (w->kind != 2) { w->w = w->rw; w->h = w->rh; }          /* app windows keep their fixed canvas size */
    w->snapped = false;
}
static void snap_window(int id, int zone) {
    win_t *w = &wins[id];
    if (!w->snapped) { w->rx = w->x; w->ry = w->y; w->rw = w->w; w->rh = w->h; }
    int zx, zy, zw, zh;
    zone_rect(zone, &zx, &zy, &zw, &zh);
    if (is_ext(id)) { w->x = zx; w->y = zy; ext_request(id, zw, zh - TITLE_H); }   /* Wayland window: the client is asked to fill the zone */
    else if (w->kind == 2) {                                          /* fixed-size app canvas: move into the zone, centre it for maximize */
        w->x = zone == Z_FULL ? zx + (zw - w->w) / 2 : zx;
        w->y = zone == Z_FULL ? zy + (zh - w->h) / 2 : zy;
        if (w->x + w->w > SCR_W) w->x = SCR_W - w->w;
        if (w->y + w->h > DOCK_Y - 4) w->y = DOCK_Y - 4 - w->h;
        if (w->x < 0) w->x = 0;
        if (w->y < 48) w->y = 48;
    } else { w->x = zx; w->y = zy; w->w = zw; w->h = zh; }
    w->snapped = true;
    raise_win(id);
}
static void snap_toggle_max(int id) { if (wins[id].snapped) unsnap(id); else snap_window(id, Z_FULL); }

#define SN_W 208
#define SN_H 80
static void snap_geom(int id, int *bx, int *by, int *px, int *py) {
    win_t *w = &wins[id];
    *bx = w->x + w->w - 64; *by = w->y + 7;
    int x = *bx + 12 - SN_W / 2;
    *px = x < 8 ? 8 : x > SCR_W - SN_W - 8 ? SCR_W - SN_W - 8 : x;
    *py = *by + 26;
}
/* the 6 zones drawn in the popup: tile A = two halves, tile B = 2x2 grid */
static void snap_zone_rect(int px, int py, int z, int *x, int *y, int *w, int *h) {
    int ax = px + 8, bx = px + 108, ty = py + 14;
    switch (z) {
    case Z_LEFT:  *x = ax + 1;  *y = ty; *w = 42; *h = 52; break;
    case Z_RIGHT: *x = ax + 47; *y = ty; *w = 42; *h = 52; break;
    case Z_TL:    *x = bx + 1;  *y = ty; *w = 42; *h = 25; break;
    case Z_TR:    *x = bx + 47; *y = ty; *w = 42; *h = 25; break;
    case Z_BL:    *x = bx + 1;  *y = ty + 27; *w = 42; *h = 25; break;
    default:      *x = bx + 47; *y = ty + 27; *w = 42; *h = 25; break;
    }
}
static int snap_zone_at(int id, int mx, int my) {
    int bx, by, px, py;
    snap_geom(id, &bx, &by, &px, &py);
    for (int z = Z_LEFT; z <= Z_BR; z++) {
        int x, y, w, h; snap_zone_rect(px, py, z, &x, &y, &w, &h);
        if (inside(mx, my, x, y, w, h)) return z;
    }
    return -1;
}
static void snap_update(int mx, int my) {
    if (snap_win >= 0) {
        int bx, by, px, py;
        if (!visible(snap_win)) snap_win = -1;
        else {
            snap_geom(snap_win, &bx, &by, &px, &py);
            if (!inside(mx, my, bx - 2, by - 2, 28, 40) && !inside(mx, my, px, py, SN_W, SN_H)) snap_win = -1;
        }
    }
    if (snap_win < 0 && drag < 0) {
        for (int k = NWIN - 1; k >= 0; k--) {
            int id = order[k];
            if (!visible(id) || !inside(mx, my, wins[id].x, wins[id].y, wins[id].w, wins[id].h)) continue;
            if (inside(mx, my, wins[id].x + wins[id].w - 64, wins[id].y + 7, 24, 24)) snap_win = id;
            break;                                              /* only the topmost window under the pointer counts */
        }
    }
}
static void draw_snap_overlay(int mx, int my) {
    if (snap_win < 0) return;
    int bx, by, px, py;
    snap_geom(snap_win, &bx, &by, &px, &py);
    int hz = snap_zone_at(snap_win, mx, my);
    gfx_shadow(px, py, SN_W, SN_H, 14, 8, 18, 140);
    glass(px, py, SN_W, SN_H, 14, GLASS_TINT, 200, 50);
    gfx_rrect(px + 8, py + 6, 8, 3, 1, C_MUTED, 255, CORNER_ALL);
    for (int z = Z_LEFT; z <= Z_BR; z++) {
        int x, y, w, h; snap_zone_rect(px, py, z, &x, &y, &w, &h);
        gfx_rrect(x, y, w, h, 5, z == hz ? th_acc : C_WHITE, z == hz ? 255 : 46, CORNER_ALL);
    }
}

/* ---------------- Saar Launcher (Alt+Space) ---------------- */
/* kind: 0 app, 1 window, 2 file, 3 calculation, 4 panel, 5 store */
typedef struct { char label[48]; int kind, arg; const char *app_id; const char *tag; } litem_t;
#define LMAX 12
#define LROWS 7                              /* search results that fit the panel */
#define LW 640
#define LH 440
#define LCOLS 6
static const lsearch_app_t launcher_apps[] = {
    { "files",      "Files",                "file manager explorer folders",    true,  0, 13 },
    { "trash",      "Trash",                "bin recycle delete",               false, 0, 14 },
    { "notepad",    "Notepad",              "editor notes text write",          true,  0, 10 },
    { "calc",       "Calculator",           "math calc arithmetic",             true,  0, 11 },
    { "settings",   "Settings",             "preferences config system",        true,  0, 12 },
    { "taskmgr",    "Task Manager",         "processes cpu memory monitor",     false, 0, 19 },
#ifdef HOSTED
    { "office",     "Office (LibreOffice)", "libreoffice docs writer sheet",    false, 0, 15 },
    { "brave",      "Brave Browser",        "web internet browser",             true,  0, 16 },
    { "store",      "App Store",            "install apps packages flatpak",    true,  0, 17 },
    { "games",      "Games",                "snake chess mines play",           false, 0, 20 },
    { "hexoshield", "HexoShield Antivirus", "antivirus security scan malware",  false, 0, 18 },
#endif
    { "p_quick",    "Quick Settings",       "toggles controls",                 false, 4, PG_QUICK },
    { "p_notif",    "Notifications",        "alerts messages",                  false, 4, PG_NOTIF },
    { "p_cal",      "Calendar",             "date clock schedule",              false, 4, PG_CAL },
    { "p_net",      "Network",              "wifi ethernet internet",           false, 4, PG_NET },
    { "p_bt",       "Bluetooth",            "wireless devices pair",            false, 4, PG_BT },
    { "p_sound",    "Sound",                "audio volume speaker",             false, 4, PG_SOUND },
    { "p_display",  "Display",              "screen brightness resolution",     false, 4, PG_DISPLAY },
    { "p_power",    "Battery and Power",    "battery charging sleep",           false, 4, PG_POWER },
    { "p_storage",  "Storage",              "disk space drives",                false, 4, PG_STORAGE },
    { "p_usb",      "USB devices",          "flash drive external",             false, 4, PG_USB },
    { "w_sysmon",   "System monitor",       "stats performance graph",          false, 1, 0 },
    { "w_about",    "About SaarOS",         "version info os",                  false, 1, 1 }
};
static lsearch_state_t lsearch;
static bool lsearch_ready;
static bool texty(const char *n) {                         /* files Notepad can show */
    size_t l = strlen(n);
    static const char *const ext[] = { ".txt", ".md", ".c", ".h", ".cfg", ".log", ".csv", ".json" };
    for (unsigned i = 0; i < 8; i++) { size_t e = strlen(ext[i]); if (l > e && !strcmp(n + l - e, ext[i])) return true; }
    return false;
}
static bool launcher_open;
static char lq[48];
static int lq_len, lsel, ln;
static litem_t litems[LMAX];
static bool lgrid;                           /* empty query: start menu tile grid */
static uint32_t lopen_tick;
static void launcher_exec(void);
enum { P_UPDATE, P_SLEEP, P_RESTART, P_SHUTDOWN, P_COUNT };
static int pfocus = -1, pconfirm = -1;       /* footer button with keyboard focus / armed for a second press */
static char pstatus[96];                     /* footer message: confirm prompt, update result */
#ifdef HOSTED
int host_power(const char *what);            /* hosted/host.c */
int host_update_start(void);
int host_update_poll(char *msg, unsigned long cap);
static bool update_pending;
#endif
static void power_press(int b) {
    bool armed = pconfirm == b;
    pconfirm = -1; pstatus[0] = 0;
    if ((b == P_RESTART || b == P_SHUTDOWN) && !armed) {
        pconfirm = b;
        ksnprintf(pstatus, sizeof pstatus, "Press %s again to confirm. Open programs end.", b == P_RESTART ? "Restart" : "Shut down");
        return;
    }
#ifdef HOSTED
    if (b == P_UPDATE) {
        if (update_pending) return;
        int r = host_update_start();
        update_pending = r == 0;
        ksnprintf(pstatus, sizeof pstatus, "%s", r == 0 ? "Checking for updates..." : r == -1 ? "No update server is set (/etc/saaros/update-url)." : "Could not start the update check.");
        return;
    }
    if (host_power(b == P_SLEEP ? "suspend" : b == P_RESTART ? "reboot" : "poweroff") != 0)
        ksnprintf(pstatus, sizeof pstatus, "Power actions work only on the installed SaarOS system.");
#else
    if (b == P_UPDATE) ksnprintf(pstatus, sizeof pstatus, "Update check needs the Linux edition.");
    else if (b == P_SLEEP) ksnprintf(pstatus, sizeof pstatus, "Sleep is not supported on this kernel yet.");
    else hw_control(b == P_RESTART ? HW_REBOOT : HW_SHUTDOWN, 0);
#endif
}
static void lsearch_ensure_init(void) {
    if (!lsearch_ready) {
        lsearch_init(&lsearch, launcher_apps, sizeof(launcher_apps) / sizeof(launcher_apps[0]));
        lsearch_ready = true;
    }
}

static char lc_(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static bool contains_ci(const char *h, const char *n) {
    if (!*n) return true;
    for (; *h; h++) { int i = 0; while (n[i] && h[i] && lc_(h[i]) == lc_(n[i])) i++; if (!n[i]) return true; }
    return false;
}
/* Precedence-aware integer calculator fallback (overflow-checked, no UB).
 * Evaluates *, / before +, - ("12 + 30 * 2" -> 72). */
static bool calc_parse_num(const char **sp, int *out) {
    const char *s = *sp;
    while (*s == ' ') s++;
    int neg = 0;
    if (*s == '-') { neg = 1; s++; }
    if (*s < '0' || *s > '9') return false;
    int64_t v = 0;
    while (*s >= '0' && *s <= '9') {
        v = v * 10 + (*s - '0');
        if (v > 2147483648LL) return false;
        s++;
    }
    if (neg) v = -v;
    if (v < (-2147483647LL - 1LL) || v > 2147483647LL) return false;
    *out = (int)v;
    *sp = s;
    return true;
}
static bool calc_parse_term(const char **sp, int *out, bool *saw_op) {
    int acc;
    if (!calc_parse_num(sp, &acc)) return false;
    for (;;) {
        const char *s = *sp;
        while (*s == ' ') s++;
        if (*s != '*' && *s != '/') { *sp = s; *out = acc; return true; }
        char op = *s++;
        int rhs;
        if (!calc_parse_num(&s, &rhs)) return false;
        if (op == '*') {
            if (__builtin_mul_overflow(acc, rhs, &acc)) return false;
        } else {
            if (rhs == 0 || (acc == (-2147483647 - 1) && rhs == -1)) return false;
            acc /= rhs;
        }
        *saw_op = true;
        *sp = s;
    }
}
static bool calc_eval(const char *s, int *out) {
    int acc;
    bool saw_op = false;
    if (!calc_parse_term(&s, &acc, &saw_op)) return false;
    for (;;) {
        while (*s == ' ') s++;
        if (!*s) { *out = acc; return saw_op; }
        if (*s != '+' && *s != '-') return false;
        char op = *s++;
        int rhs;
        if (!calc_parse_term(&s, &rhs, &saw_op)) return false;
        if (op == '+') {
            if (__builtin_add_overflow(acc, rhs, &acc)) return false;
        } else {
            if (__builtin_sub_overflow(acc, rhs, &acc)) return false;
        }
        saw_op = true;
    }
}
static bool calc_eval_display(const char *expr, char *out, size_t cap) {
    extern void *saar_calc_new(void) __attribute__((weak));
    extern int saar_calc_eval(void *, const char *, char *, unsigned long) __attribute__((weak));
    static void *lcalc_h;
    int v;
    if (saar_calc_new && saar_calc_eval && expr[0]) {
        /* Only send plausible math expressions to Rust calculator so app names don't evaluate as errors. */
        bool has_digit = false, has_math = false;
        for (const char *p = expr; *p; p++) {
            if (*p >= '0' && *p <= '9') has_digit = true;
            if (*p == '+' || *p == '-' || *p == '*' || *p == '/' || *p == '^' || *p == '(' || *p == ')') has_math = true;
        }
        if (has_digit && has_math) {
            if (!lcalc_h) lcalc_h = saar_calc_new();
            if (lcalc_h && saar_calc_eval(lcalc_h, expr, out, (unsigned long)cap) >= 0 && out[0]) {
                return true;
            }
        }
    }
    if (calc_eval(expr, &v)) {
        ksnprintf(out, cap, "%d", v);
        return true;
    }
    return false;
}
static void launcher_rebuild(void) {
    lsearch_ensure_init();
    lsearch_set_query(&lsearch, lq);
    ln = 0;
    const char *nq = lsearch_norm_query(&lsearch);
    int nq_len = (int)strlen(nq);
    char calc_out[40];
    if (!lsearch_is_empty_query(&lsearch) && calc_eval_display(nq, calc_out, sizeof(calc_out))) {
        ksnprintf(litems[ln].label, sizeof(litems[ln].label), "= %s", calc_out);
        litems[ln].kind = 3; litems[ln].arg = 0; litems[ln].app_id = NULL; litems[ln].tag = NULL; ln++;
    }
    lgrid = lsearch_is_empty_query(&lsearch);
    int cap = lgrid ? LMAX : LROWS;
    if (lgrid) {
        lsearch_empty_data_t ed;
        lsearch_empty_query_data(&lsearch, &ed);
        for (size_t i = 0; i < ed.recent_count && ln < cap; i++) {
            const lsearch_app_t *a = ed.recent[i];
            ksnprintf(litems[ln].label, sizeof(litems[ln].label), "%s", a->name);
            litems[ln].kind = a->kind; litems[ln].arg = a->arg; litems[ln].app_id = a->id; litems[ln].tag = "Recent"; ln++;
        }
        for (size_t i = 0; i < ed.pinned_count && ln < cap; i++) {
            const lsearch_app_t *a = ed.pinned[i];
            bool dup = false;
            for (int j = 0; j < ln; j++) if (litems[j].app_id && !strcmp(litems[j].app_id, a->id)) { dup = true; break; }
            if (dup) continue;
            ksnprintf(litems[ln].label, sizeof(litems[ln].label), "%s", a->name);
            litems[ln].kind = a->kind; litems[ln].arg = a->arg; litems[ln].app_id = a->id; litems[ln].tag = "Pinned"; ln++;
        }
        for (size_t i = 0; i < sizeof(launcher_apps) / sizeof(launcher_apps[0]) && ln < cap; i++) {   /* then every other app */
            const lsearch_app_t *a = &launcher_apps[i];
            if (a->kind != 0) continue;
            bool dup = false;
            for (int j = 0; j < ln; j++) if (litems[j].app_id && !strcmp(litems[j].app_id, a->id)) { dup = true; break; }
            if (dup) continue;
            ksnprintf(litems[ln].label, sizeof(litems[ln].label), "%s", a->name);
            litems[ln].kind = a->kind; litems[ln].arg = a->arg; litems[ln].app_id = a->id; litems[ln].tag = NULL; ln++;
        }
    } else {
        size_t rc = lsearch_result_count(&lsearch);
        for (size_t i = 0; i < rc && ln < cap; i++) {
            const lsearch_app_t *a = lsearch_result_at(&lsearch, i);
            if (!a) continue;
            ksnprintf(litems[ln].label, sizeof(litems[ln].label), "%s", a->name);
            litems[ln].kind = a->kind; litems[ln].arg = a->arg; litems[ln].app_id = a->id; litems[ln].tag = NULL; ln++;
        }
#ifdef HOSTED
        if (nq_len >= 2) {                                      /* App Store: catalog apps by name, or all of them for "store"/"install" */
            bool all = contains_ci("app store", nq) || contains_ci("install", nq);
            for (int i = 0; i < host_store_count() && ln < cap; i++)
                if (all || contains_ci(host_store_name(i), nq)) {
                    int st = host_store_state(i);
                    ksnprintf(litems[ln].label, sizeof(litems[ln].label), st == 1 ? "Open %s" : st == 2 ? "Installing %s..." : "Install %s", host_store_name(i));
                    litems[ln].kind = 5; litems[ln].arg = i; litems[ln].app_id = NULL; litems[ln].tag = NULL; ln++;
                }
        }
#endif
        if (nq_len > 0) {                                       /* file search across ramdisk + SaarFS */
            char nm[32]; uint32_t sz;
            for (int i = 0; ln < cap && vfs_readdir(i, nm, &sz) == 0; i++)
                if (contains_ci(nm, nq)) {
                    ksnprintf(litems[ln].label, sizeof(litems[ln].label), "%s", nm);
                    litems[ln].kind = 2; litems[ln].arg = (int)sz; litems[ln].app_id = NULL; litems[ln].tag = NULL; ln++;
                }
        }
    }
    if (lsel >= ln) lsel = ln ? ln - 1 : 0;
}
static void launcher_set(bool on) { launcher_open = on; lq[0] = 0; lq_len = 0; lsel = 0; pfocus = pconfirm = -1; pstatus[0] = 0; if (on) { snap_win = -1; lopen_tick = (uint32_t)timer_ticks(); launcher_rebuild(); } }
#ifdef HOSTED
extern void host_recent_save(const lsearch_state_t *st) __attribute__((weak));
void gui_launcher_test(const char *q) { launcher_set(true); ksnprintf(lq, sizeof lq, "%s", q); lq_len = (int)strlen(lq); launcher_rebuild(); }   /* test hook (host.c) */
void gui_launcher_enter(int sel) { lsel = sel; launcher_exec(); }
void gui_launcher_recent_add(const char *id) { lsearch_ensure_init(); lsearch_note_recent(&lsearch, id); }
#endif
static void launcher_exec(void) {
    if (lsel < 0 || lsel >= ln) return;
    litem_t *it = &litems[lsel];
    if (it->app_id) {
        lsearch_ensure_init();
        lsearch_note_recent(&lsearch, it->app_id);
#ifdef HOSTED
        if (host_recent_save) host_recent_save(&lsearch);
#endif
    }
    if (it->kind == 1) { wins[it->arg].open = true; wins[it->arg].desk = cur_desk; raise_win(it->arg); }
    else if (it->kind == 0 && it->arg == 15) office_launch();
    else if (it->kind == 0 && it->arg == 16) brave_launch();
    else if (it->kind == 0 && it->arg == 17) store_launch();
    else if (it->kind == 0 && it->arg == 18) hexo_launch();
#ifdef HOSTED
    else if (it->kind == 5) host_store_action(it->arg);
#endif
    else if (it->kind == 0) {
        int s = slot_by_name(app_for(it->arg));
        if (s >= 0) app_bring(s);
        else if (!pending_launch) gui_launch_request(app_for(it->arg), arg_for(it->arg));
    }
    else if (it->kind == 2) {                                   /* a file: Notepad for text, otherwise show it in Files */
        char nm[48]; ksnprintf(nm, sizeof nm, "%s", it->label);
        const char *an = texty(nm) ? "notepad" : "files"; int s = slot_by_name(an);
        if (s >= 0) app_bring(s);
        else if (!pending_launch) gui_launch_request(an, nm);
    }
    else if (it->kind == 4) { int pg = it->arg; launcher_set(false); panels_open_page(pg); return; }
    launcher_set(false);
}
static void launcher_key(unsigned char c) {
    if (c == 27) { launcher_set(false); return; }
    if (c == '\t') { pfocus = pfocus + 1 < P_COUNT ? pfocus + 1 : -1; pconfirm = -1; pstatus[0] = 0; return; }
    if (c == '\n') { if (pfocus >= 0) power_press(pfocus); else launcher_exec(); return; }
    pfocus = pconfirm = -1; pstatus[0] = 0;
    int step = lgrid ? LCOLS : 1;
    if (c == KEY_UP) { if (lsel >= step) lsel -= step; return; }
    if (c == KEY_DOWN) { if (lsel + step < ln) lsel += step; else if (lgrid && ln && lsel / step < (ln - 1) / step) lsel = ln - 1; return; }
    if (lgrid && c == KEY_LEFT) { if (lsel > 0) lsel--; return; }
    if (lgrid && c == KEY_RIGHT) { if (lsel + 1 < ln) lsel++; return; }
    if (c == KEY_HOME) { lsel = 0; return; }
    if (c == KEY_END) { if (ln > 0) lsel = ln - 1; return; }
    if (c == '\b') { if (lq_len) lq[--lq_len] = 0; lsel = 0; }
    else if (c >= 32 && c < 127 && lq_len < 44) { lq[lq_len++] = (char)c; lq[lq_len] = 0; lsel = 0; }
    else return;
    launcher_rebuild();
}
/* bottom-anchored above the dock; fixed size so the search field never jumps while typing */
static void launcher_box(int *x, int *y, int *w, int *h) {
    *w = LW; *h = LH; *x = (SCR_W - LW) / 2; *y = DOCK_Y - LH - 14;
    if (*y < 8) *y = 8;
}
static void power_rect(int b, int x, int y, int *bx, int *by, int *bw, int *bh) {
    static const int off[P_COUNT] = { 80, LW - 308, LW - 222, LW - 130 }, wid[P_COUNT] = { 132, 78, 84, 106 };
    *bx = x + off[b]; *by = y + LH - 33; *bw = wid[b]; *bh = 26;
}
static int power_hit(int mx, int my) {
    int x, y, w, h, bx, by, bw, bh;
    launcher_box(&x, &y, &w, &h);
    for (int b = 0; b < P_COUNT; b++) { power_rect(b, x, y, &bx, &by, &bw, &bh); if (inside(mx, my, bx, by, bw, bh)) return b; }
    return -1;
}
static void launcher_item_rect(int i, int x, int y, int *ix, int *iy, int *iw, int *ih) {
    if (lgrid) { *iw = 96; *ih = 92; *ix = x + 20 + (i % LCOLS) * 101; *iy = y + 150 + (i / LCOLS) * 100; }
    else       { *iw = LW - 32; *ih = 34; *ix = x + 16; *iy = y + 120 + i * 36; }
}
static int launcher_hit(int mx, int my) {
    int x, y, w, h, ix, iy, iw, ih;
    launcher_box(&x, &y, &w, &h);
    for (int i = 0; i < ln; i++) {
        launcher_item_rect(i, x, y, &ix, &iy, &iw, &ih);
        if (inside(mx, my, ix, iy, iw, ih)) return i;
    }
    return -1;
}
/* app artwork from the dock; other results get an accent tile with their initial */
static void launcher_icon(const litem_t *it, int x, int y) {
    if (it->kind == 0) {
        ditem_t d = { I_SYSTEM, it->arg, NULL, 0 };
        for (int i = 0; i < NDOCK; i++) if (dock[i].kind != I_SEP && dock[i].action == it->arg) { d = dock[i]; break; }
        draw_icon(&d, x, y, false);
        return;
    }
    char c[2] = { it->kind == 3 ? '=' : it->label[0], 0 };
    gfx_rrect_grad(x, y, TILE, TILE, 13, th_acc2, th_acc, 255, CORNER_ALL);
    gfx_text_aa(x + (TILE - gfx_text_width(c, 2)) / 2, y + (TILE - font_height[2]) / 2, c, th_on, 2);
}
static const char *launcher_short_name(const litem_t *it) {
    if (it->kind == 0) {
        if (it->arg == 19) return "Tasks";
        for (int i = 0; i < NDOCK; i++) if (dock[i].kind != I_SEP && dock[i].action == it->arg) return dock[i].label;
    }
    return it->label;
}
static void draw_launcher(int mx, int my) {
    if (!launcher_open) return;
    static int last_mx = -1, last_my = -1;
    int x, y, w, h, ix, iy, iw, ih;
    launcher_box(&x, &y, &w, &h);
    if (mx != last_mx || my != last_my) {                   /* hover selects only when the pointer moves, so arrow keys still work */
        int hit = launcher_hit(mx, my);
        if (hit >= 0) lsel = hit;
        last_mx = mx; last_my = my;
    }
    int t = (int)((uint32_t)timer_ticks() - lopen_tick), dur = (int)timer_hz() / 5;   /* 200 ms ease-out */
    if (t > dur) t = dur;
    int left = 256 - t * 256 / dur, ease = 256 - left * left / 256;
    gfx_rrect(0, 0, SCR_W, SCR_H, 0, RGB(0, 0, 0), 140 * ease / 256, CORNER_ALL);
    y += 48 * (256 - ease) / 256;
    gfx_glow(x, y, w, h, 24, 6, 44, 110 * ease / 256, th_acc);
    gfx_shadow(x, y, w, h, 24, 18, 32, 170);
    if (theme_glass()) gfx_rrect(x, y, w, h, 24, RGB(0, 0, 0), 215, CORNER_ALL);   /* modal: Glass has no blur, so keep window text behind from mixing with ours */
    glass(x, y, w, h, 24, GLASS_TINT, 215, 58);
    gfx_rrect_grad(x + 1, y + 1, w - 2, 96, 23, th_acc, GLASS_TINT, 55, CORNER_TL | CORNER_TR);   /* accent wash */
    gfx_rrect_grad(x + 80, y, w - 160, 2, 1, th_acc2, th_acc, 255, CORNER_ALL);

    gfx_glow(x + 20, y + 14, 36, 36, 11, 2, 12, 150, th_acc);                                 /* header */
    gfx_rrect_grad(x + 20, y + 14, 36, 36, 11, th_acc2, th_acc, 255, CORNER_ALL);
    gfx_text_aa(x + 38 - gfx_text_width("S", 2) / 2, y + 32 - font_height[2] / 2, "S", th_on, 2);
    clock_t_ ck; char ts[16] = "";
    const char *hello = "Welcome";
    if (clock_now(&ck)) {
        clock_fmt_time(ts, sizeof ts, &ck);
        hello = ck.h < 12 ? "Good morning" : ck.h < 17 ? "Good afternoon" : "Good evening";
    }
    gfx_text_aa(x + 68, y + 22, hello, C_TEXT, 2);
    gfx_text_aa(x + w - 24 - gfx_text_width(ts, 2), y + 22, ts, C_TEXT, 2);

    gfx_rrect(x + 16, y + 62, w - 32, 42, 21, C_WHITE, 24, CORNER_ALL);                      /* search pill */
    gfx_rrect_ring(x + 16, y + 62, w - 32, 42, 21, 1, th_acc2, 170);
    gfx_rrect_ring(x + 32, y + 74, 13, 13, 6, 2, C_MUTED, 255);                               /* magnifier */
    gfx_line(x + 42, y + 85, x + 47, y + 90, C_MUTED, 255);
    gfx_line(x + 42, y + 86, x + 47, y + 91, C_MUTED, 200);
    int tx = x + 58;
    if (lq_len) gfx_text_aa(tx, y + 74, lq, C_TEXT, 0);
    else gfx_text_aa(tx, y + 74, "Search apps, files, or type a calculation", C_MUTED, 0);
    if ((timer_ticks() / 50) & 1) gfx_rect(tx + gfx_text_width(lq, 0) + 1, y + 74, 2, 18, th_acc2);

    if (lgrid) gfx_text_aa(x + 24, y + 120, "Apps", C_MUTED, 1);
    if (!ln) gfx_text_aa(x + 28, y + 128, "No matches", C_MUTED, 0);
    for (int i = 0; i < ln; i++) {
        const litem_t *it = &litems[i];
        bool sel = i == lsel;
        launcher_item_rect(i, x, y, &ix, &iy, &iw, &ih);
        int late = dur - t - (dur / 2 - i * dur / 24);          /* tiles rise one after another */
        if (late > 0) iy += late;
        if (sel) {
            gfx_rrect_grad(ix, iy, iw, ih, 14, th_acc2, th_acc, 75, CORNER_ALL);
            gfx_rrect_ring(ix, iy, iw, ih, 14, 1, th_acc2, 200);
        }
        if (lgrid) {
            const char *name = launcher_short_name(it);
            launcher_icon(it, ix + (iw - TILE) / 2, iy + (sel ? 9 : 13));
            gfx_text_aa(ix + (iw - gfx_text_width(name, 0)) / 2, iy + 64, name, C_TEXT, sel ? 1 : 0);
            if (it->tag && it->tag[0] == 'R') gfx_rrect(ix + iw - 14, iy + 8, 6, 6, 3, th_acc2, 255, CORNER_ALL);   /* recent */
        } else {
            const char *tag = it->tag ? it->tag : (it->kind == 0 ? "App" : it->kind == 1 ? "Window" : it->kind == 2 ? "File" : it->kind == 4 ? "Panel" : it->kind == 5 ? "Store" : "Result");
            gfx_rrect(ix + 8, iy + 5, 24, 24, 8, th_acc, sel ? 255 : 120, CORNER_ALL);
            char c[2] = { it->kind == 3 ? '=' : it->label[0], 0 };
            gfx_text_aa(ix + 20 - gfx_text_width(c, 1) / 2, iy + 8, c, th_on, 1);
            gfx_text_aa(ix + 42, iy + 8, it->label, C_TEXT, sel ? 1 : 0);
            gfx_text_aa(ix + iw - 12 - gfx_text_width(tag, 0), iy + 8, tag, C_MUTED, 0);
        }
    }
    gfx_rrect(x + 24, y + h - 36, w - 48, 1, 0, C_WHITE, 36, CORNER_ALL);
#ifdef HOSTED
    if (update_pending && host_update_poll(pstatus, sizeof pstatus)) update_pending = false;
#endif
    if (pstatus[0]) gfx_text_aa(x + 24, y + h - 58, pstatus, C_TEXT, 0);
    gfx_text_aa(x + 24, y + h - 28, "v" OS_VERSION, C_MUTED, 0);
    static const char *const PNAME[P_COUNT] = { "Check updates", "Sleep", "Restart", "Shut down" };
    for (int b = 0; b < P_COUNT; b++) {
        int bx, by, bw, bh;
        power_rect(b, x, y, &bx, &by, &bw, &bh);
        bool hot = b == pfocus || inside(mx, my, bx, by, bw, bh), armed = b == pconfirm;
        uint32_t col = armed || b == P_SHUTDOWN ? RGB(0xCF, 0x2C, 0x42) : th_acc;
        gfx_rrect(bx, by, bw, bh, 13, hot || armed ? col : C_WHITE, hot || armed ? 150 : 22, CORNER_ALL);
        gfx_rrect_ring(bx, by, bw, bh, 13, 1, col, hot || armed ? 255 : 110);
        const char *t = armed ? "Confirm" : PNAME[b];
        gfx_text_aa(bx + (bw - gfx_text_width(t, 0)) / 2, by + 4, t, C_TEXT, 0);
    }
}

/* ---------------- windows ---------------- */
static void draw_bar(int x, int y, int w, int pct, uint32_t color) {
    gfx_rrect(x, y, w, 8, 4, C_TRACK, 255, CORNER_ALL);
    int fw = w * pct / 100;
    if (pct > 0) {
        if (fw < 8) fw = 8;
        gfx_rrect_grad(x, y, fw, 8, 4, gfx_blend(color, C_WHITE, 70), color, 255, CORNER_ALL);
    }
}
static void row(int x, int y, int w, const char *label, const char *value, int pct, uint32_t color) {
    gfx_text_aa(x, y, label, C_MUTED, 0);
    gfx_text_aa(x + w - gfx_text_width(value, 1), y, value, C_TEXT, 1);
    if (pct >= 0) draw_bar(x, y + 24, w, pct, color);
}

static void draw_window(int id, int mx, int my) {
    win_t *w = &wins[id];
    bool focused = order[NWIN - 1] == id;
    char a[64], b[64];
    bool clear = theme_glass() != 0;
    gfx_set_clear_keys(clear, th_pal.paper, th_pal.surf);
    if (focused && !clear) gfx_glow(w->x, w->y, w->w, w->h, RADIUS, 6, 28, 72, th_acc);                 /* soft accent halo on the focused window */
    if (!clear) gfx_shadow(w->x, w->y, w->w, w->h, RADIUS, 12, 28, focused ? 175 : 115);
    gfx_rrect(w->x, w->y, w->w, w->h, RADIUS, C_SURFACE, clear ? glass_alpha(w->x, w->y, w->w, w->h, 80, 20) : 255, CORNER_ALL);
    bool lt = theme_light() != 0;                                                              /* Light appearance: title bar from the palette, Dark keeps its exact colours */
    uint32_t tb0 = lt ? (focused ? th_pal.surf2 : th_pal.surf) : (focused ? RGB(0x2A, 0x2B, 0x35) : RGB(0x22, 0x23, 0x2B)), tb1 = lt ? th_pal.tile : RGB(0x1B, 0x1C, 0x23), tbl = lt ? th_pal.border : RGB(0x2E, 0x2F, 0x3A);
    gfx_rrect_grad(w->x, w->y, w->w, TITLE_H, RADIUS, tb0, tb1, clear ? 45 : 255, CORNER_TL | CORNER_TR);
    gfx_rrect(w->x + RADIUS, w->y + 1, w->w - 2 * RADIUS, 1, 0, C_WHITE, focused ? 36 : 18, CORNER_ALL);   /* top light edge */
    gfx_rect(w->x, w->y + TITLE_H - 1, w->w, 1, focused ? gfx_blend(tb1, th_acc, 170) : tbl);
    gfx_rrect_grad(w->x + 14, w->y + 11, 16, 16, 5, focused ? th_acc2 : (lt ? th_pal.faint : RGB(0x5C, 0x5E, 0x72)), focused ? th_acc : (lt ? th_pal.muted : RGB(0x3E, 0x40, 0x52)), 255, CORNER_ALL);   /* window mark */
    gfx_text_aa(w->x + 38, w->y + (TITLE_H - font_height[1]) / 2, w->title, focused ? C_TEXT : C_MUTED, 1);

    int bx = w->x + w->w - 36, by = w->y + 7;                           /* close */
    bool hv = inside(mx, my, bx, by, 24, 24);
    gfx_rrect(bx, by, 24, 24, 8, hv ? C_DANGER : C_WHITE, hv ? 255 : 14, CORNER_ALL);
    uint32_t gc = hv ? C_WHITE : C_MUTED;
    gfx_line(bx + 8, by + 8, bx + 16, by + 16, gc, 255);  gfx_line(bx + 8, by + 9, bx + 16, by + 17, gc, 160);
    gfx_line(bx + 16, by + 8, bx + 8, by + 16, gc, 255);  gfx_line(bx + 16, by + 9, bx + 8, by + 17, gc, 160);
    int mxb = w->x + w->w - 64;                                         /* maximize / snap-layouts button */
    bool mh = inside(mx, my, mxb, by, 24, 24);
    gfx_rrect(mxb, by, 24, 24, 8, mh ? th_acc : C_WHITE, mh ? 255 : 14, CORNER_ALL);
    gfx_rrect_ring(mxb + 7, by + 7, 10, 10, 2, 1, mh ? th_on : C_MUTED, 255);
    gfx_rect(mxb + 8, by + 8, 8, 1, mh ? th_on : C_MUTED);

    int cx = w->x + 18, cw = w->w - 36, cy = w->y + TITLE_H + 18;
    if (w->kind == 2) {
        if (w->canvas) gfx_blit_round_bottom(w->x, w->y + TITLE_H, w->cw, w->ch, w->canvas, RADIUS);
    } else if (w->kind == 0) {                                          /* System */
        uint32_t total = pmm_total_count() * 4, freek = pmm_free_count() * 4, used = total - freek;
        ksnprintf(b, sizeof(b), "%u / %u MiB", used / 1024, total / 1024);
        row(cx, cy, cw, "Memory", b, (int)(used * 100 / (total ? total : 1)), C_ACCENT); cy += 52;
        uint32_t hs = heap_size() / 1024, hu = hs - heap_free_bytes() / 1024;
        ksnprintf(b, sizeof(b), "%u / %u KiB", hu, hs);
        row(cx, cy, cw, "Kernel heap", b, (int)(hu * 100 / (hs ? hs : 1)), C_TEAL); cy += 52;
        if (fs_ready()) {
            uint32_t ts = ata_sectors() / 2, fr = fs_free_sectors() / 2;
            ksnprintf(b, sizeof(b), "%u MiB free", fr / 1024);
            row(cx, cy, cw, "Disk", b, (int)((ts - fr) * 100 / (ts ? ts : 1)), C_WARN);
        } else row(cx, cy, cw, "Disk", "not formatted", 0, C_WARN);
        cy += 52;
        uint32_t s = timer_ticks() / timer_hz();
        ksnprintf(a, sizeof(a), "%u min %u s", s / 60, s % 60);
        row(cx, cy, cw, "Uptime", a, -1, 0);
    } else {                                                            /* About */
        gfx_glow(cx, cy, 56, 56, 16, 4, 12, 90, th_acc);
        gfx_rrect_grad(cx, cy, 56, 56, 16, th_acc2, th_acc, 255, CORNER_ALL);
        gfx_rrect(cx + 1, cy + 1, 54, 26, 15, C_WHITE, 36, CORNER_TL | CORNER_TR);
        gfx_text_aa(cx + 28 - gfx_text_width("S", 3) / 2, cy + 4, "S", th_on, 3);
        gfx_text_aa(cx + 70, cy + 2, OS_NAME, C_TEXT, 2);
        ksnprintf(b, sizeof(b), "Version %s", OS_VERSION);
        gfx_text_aa(cx + 70, cy + 32, b, C_MUTED, 0);
        cy += 76;
        gfx_text_aa(cx, cy, "A 64-bit operating system", C_TEXT, 0); cy += 22;
        gfx_text_aa(cx, cy, "written from scratch.", C_TEXT, 0); cy += 30;
        ksnprintf(b, sizeof(b), "%ux%u display, apps in user mode", gfx_width(), gfx_height());
        gfx_text_aa(cx, cy, b, C_MUTED, 0);
    }
    gfx_rrect_ring(w->x, w->y, w->w, w->h, RADIUS, 1, focused ? th_acc : C_WHITE, focused ? 150 : 30);   /* hairline border, drawn last so app canvases don't cover it */
}

static void draw_cursor(int mx, int my) {
    for (int r = 0; r < 18; r++)
        for (int c = 0; c < 12; c++) {
            char p = cursor_art[r][c];
            if (p == '#') gfx_pixel(mx + c, my + r, RGB(0, 0, 0));
            else if (p == '.') gfx_pixel(mx + c, my + r, RGB(0xFF, 0xFF, 0xFF));
        }
}

static void pill(int x, int y, int w, int h) { glass(x, y, w, h, h / 2, GLASS_TINT, 150, 40); }

static int clock_pill_x, clock_pill_w;
static void draw_topbar(void) {
    static const char *const DAY3[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    static const char *const MON3[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    int h, m;
    char t[40];
    pill(12, 12, 112, 30);                                       /* brand */
    gfx_glow(22, 19, 16, 16, 5, 1, 7, 110, th_acc);
    gfx_rrect_grad(22, 19, 16, 16, 5, th_acc2, th_acc, 255, CORNER_ALL);
    gfx_text_aa(30 - gfx_text_width("S", 1) / 2, 18, "S", th_on, 1);
    gfx_text_aa(46, 17, OS_NAME, C_TEXT, 1);
    clock_t_ ck; char ts[16];
    if (clock_now(&ck)) { clock_fmt_time(ts, sizeof ts, &ck); ksnprintf(t, sizeof(t), "%s %d %s   %s", DAY3[ck.wd], ck.d, MON3[ck.mo - 1], ts); }
    else { uint32_t u = timer_ticks() / timer_hz(); h = (int)(u / 3600 % 24); m = (int)(u / 60 % 60); ksnprintf(t, sizeof(t), "%02d:%02d", h, m); }
    int tw = gfx_text_width(t, 1) + 28;
    clock_pill_x = SCR_W - 12 - tw; clock_pill_w = tw;
    pill(SCR_W - 12 - tw, 12, tw, 30);
    gfx_text_aa(SCR_W - 12 - tw + 14, 17, t, C_TEXT, 1);
    panels_draw_tray(clock_pill_x - 8, 12);
    pill(pill_x(0) - 8, 12, NDESK * 26 + 4, 30);                 /* virtual desktop switcher */
    for (int i = 0; i < NDESK; i++) {
        bool cur = i == cur_desk;
        if (cur) gfx_glow(pill_x(i), 22, 20, 10, 5, 0, 6, 120, th_acc);
        gfx_rrect(pill_x(i) + (cur ? 0 : 5), 22, cur ? 20 : 10, 10, 5, cur ? th_acc2 : RGB(0x7A, 0x7D, 0x92), 255, CORNER_ALL);
    }
}

/* big clock + date on the desktop, under the top bar */
static void draw_widget(void) {
    static const char *const DAY[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
    static const char *const MON[] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };
    int h, m;
    char t[16], d[48];
    clock_t_ wc = { 0 };
    if (clock_now(&wc)) clock_fmt_time(t, sizeof t, &wc);
    else { uint32_t u = timer_ticks() / timer_hz(); h = (int)(u / 3600 % 24); m = (int)(u / 60 % 60); ksnprintf(t, sizeof(t), "%02d:%02d", h, m); }
    gfx_text_aa(35, 61, t, RGB(0x00, 0x00, 0x00), 3);                           /* soft drop shadow keeps the clock readable on bright wallpapers */
    gfx_text_aa(34, 58, t, RGB(0xFA, 0xF6, 0xF6), 3);
    if (wc.y) ksnprintf(d, sizeof(d), "%s, %d %s", DAY[wc.wd], wc.d, MON[wc.mo - 1]);
    else ksnprintf(d, sizeof(d), "Welcome to %s", OS_NAME);
    gfx_text_aa(39, 110, d, RGB(0x00, 0x00, 0x00), 2);
    gfx_text_aa(38, 108, d, RGB(0xF0, 0xE9, 0xEA), 2);
    gfx_rrect(38, 144, 40, 3, 1, th_acc, 255, CORNER_ALL);
}


/* ---------------- adaptive context menu ---------------- */
static void ctx_run_launcher(void) { launcher_set(true); }
static void ctx_run_personalize(void) {
    int s = slot_by_name("settings");
    if (s >= 0) app_bring(s);
    else if (!pending_launch) gui_launch_request("settings", "");
}
static void ctx_run_sysinfo(void) { wins[0].open = true; wins[0].desk = cur_desk; raise_win(0); }
static void ctx_run_about(void)   { wins[1].open = true; wins[1].desk = cur_desk; raise_win(1); }
static void ctx_run_files(void)   { int s = slot_by_name("files"); if (s >= 0) app_bring(s); else if (!pending_launch) gui_launch_request("files", ""); }
static void ctx_run_quick(void)   { panels_open_page(PG_QUICK); }
static void ctx_run_notifs(void)  { panels_open_page(PG_NOTIF); }

/* Action registry. Business logic stays in the callbacks; menu code only renders/dispatches. */
static const ctx_action_t ctx_actions[] = {
    { "desktop.launcher",    "Open Launcher",      CTX_TARGET_DESKTOP, NULL, ctx_run_launcher },
    { "desktop.personalize", "Personalize",        CTX_TARGET_DESKTOP, NULL, ctx_run_personalize },
    { "desktop.files",       "Open Files",         CTX_TARGET_DESKTOP, NULL, ctx_run_files },
    { "desktop.quick",       "Quick Settings",     CTX_TARGET_DESKTOP, NULL, ctx_run_quick },
    { "desktop.notifs",      "Notifications",      CTX_TARGET_DESKTOP, NULL, ctx_run_notifs },
    { "desktop.sysinfo",     "System Information", CTX_TARGET_DESKTOP, NULL, ctx_run_sysinfo },
    { "desktop.about",       "About SaarOS",       CTX_TARGET_DESKTOP, NULL, ctx_run_about },
};
#define CTX_NACTIONS ((int)(sizeof(ctx_actions) / sizeof(ctx_actions[0])))

static bool context_over(int x, int y) {
    return context_open && inside(x, y, context_x, context_y, CTX_W, CTX_H);
}
static void context_show(int x, int y) {
    ctx_count = ctxmenu_build(ctx_actions, CTX_NACTIONS, CTX_TARGET_DESKTOP, ctx_items, CTX_MAX_ITEMS);
    if (ctx_count == 0) return;
    context_x = x; context_y = y;
    if (context_x + CTX_W > SCR_W - 8) context_x = SCR_W - CTX_W - 8;
    if (context_y + CTX_H > DOCK_Y - 8) context_y = DOCK_Y - CTX_H - 8;
    if (context_x < 8) context_x = 8;
    if (context_y < 48) context_y = 48;
    context_open = true;
    context_selected = 0;
    ctx_mx = x; ctx_my = y;
    launcher_set(false);
    snap_win = -1;
}
static void context_action(int item) {
    context_open = false;
    if (item < 0 || item >= ctx_count) return;
    const ctx_action_t *a = &ctx_actions[ctx_items[item]];
    ctxmenu_record_use(a->id, timer_ticks());
    a->run();
}
static void draw_context_menu(int mx, int my) {
    if (!context_open) return;
    gfx_shadow(context_x, context_y, CTX_W, CTX_H, 16, 10, 22, 160);
    if (theme_glass()) gfx_rrect(context_x, context_y, CTX_W, CTX_H, 16, RGB(0, 0, 0), 215, CORNER_ALL);   /* same backing as the launcher */
    glass(context_x, context_y, CTX_W, CTX_H, 16, GLASS_TINT, 205, 52);
    bool moved = mx != ctx_mx || my != ctx_my;
    ctx_mx = mx; ctx_my = my;
    for (int i = 0; i < ctx_count; i++) {
        int y = context_y + 8 + i * CTX_ROW;
        if (moved && inside(mx, my, context_x + 6, y, CTX_W - 12, CTX_ROW - 2)) context_selected = i;
        if (context_selected == i) {
            gfx_rrect(context_x + 6, y, CTX_W - 12, CTX_ROW - 2, 9, th_acc, 80, CORNER_ALL);
            gfx_rrect_ring(context_x + 6, y, CTX_W - 12, CTX_ROW - 2, 9, 1, th_acc, 140);
        }
        gfx_text_aa(context_x + 18, y + 8, ctx_actions[ctx_items[i]].label, C_TEXT, context_selected == i ? 1 : 0);
    }
}
static bool context_handle_left(int mx, int my) {
    if (!context_open) return false;
    if (!context_over(mx, my)) { context_open = false; return true; }
    int row = (my - context_y - 8) / CTX_ROW;
    if (row >= 0 && row < ctx_count) context_action(row);
    else context_open = false;
    return true;
}
static bool context_handle_key(unsigned char c) {
    if (!context_open) return false;
    if (c == 27) { context_open = false; return true; }
    if (ctx_count <= 0) return true;
    if (c == KEY_HOME) { context_selected = 0; return true; }
    if (c == KEY_END) { context_selected = ctx_count - 1; return true; }
    if (c == KEY_UP) { context_selected = (context_selected + ctx_count - 1) % ctx_count; return true; }
    if (c == KEY_DOWN) { context_selected = (context_selected + 1) % ctx_count; return true; }
    if (c == '\n' || c == '\r') { context_action(context_selected); return true; }
    return true; /* keep keyboard focus inside the open menu */
}

static void handle_right_click(int mx, int my) {
    if (context_open) { context_open = false; return; }
    if (panels_is_open()) { panels_close(); return; }
    if (launcher_open || snap_win >= 0) return;
    if (my < 44 || (my >= DOCK_Y - 4 && my < SCR_H)) return;
    for (int k = NWIN - 1; k >= 0; k--) {
        int id = order[k];
        if (visible(id) && inside(mx, my, wins[id].x, wins[id].y, wins[id].w, wins[id].h)) {
            if (wins[id].kind == 2 && my >= wins[id].y + TITLE_H) { raise_win(id); push_event_to(id - APP0, EV_MOUSE_RIGHT, mx - wins[id].x, my - wins[id].y - TITLE_H, 2); }   /* the app draws its own context menu */
            return;
        }
    }
    context_show(mx, my);
}

/* ---------------- input ---------------- */
static void handle_mouse(int mx, int my, bool pressed, bool released, bool down) {
    if (pressed && context_handle_left(mx, my)) return;
    if (pressed && panels_click(mx, my)) { launcher_set(false); return; }
    if (pressed && launcher_open) {                                      /* click outside the launcher dismisses it */
        int lx, ly, lw, lh;
        launcher_box(&lx, &ly, &lw, &lh);
        if (!inside(mx, my, lx, ly, lw, lh)) launcher_set(false);
        else if (power_hit(mx, my) >= 0) power_press(power_hit(mx, my));
        else { int hit = launcher_hit(mx, my); if (hit >= 0) { lsel = hit; launcher_exec(); } }
        return;
    }
    if (pressed && snap_win >= 0) {
        int z = snap_zone_at(snap_win, mx, my);
        if (z >= 0) { snap_window(snap_win, z); snap_win = -1; return; }
    }
    if (pressed && my >= 12 && my < 42 && inside(mx, my, clock_pill_x, 12, clock_pill_w, 30)) { panels_open_page(PG_CAL); return; }
    if (pressed && inside(mx, my, 12, 12, 112, 30)) { launcher_set(true); return; }   /* SaarOS pill = start button */
    if (pressed && my < 44) {                                            /* desktop pills */
        for (int i = 0; i < NDESK; i++) if (inside(mx, my, pill_x(i) - 2, 12, 24, 30)) { switch_desk(i); return; }
    }
    if (pressed) {
        if (my >= DOCK_Y - 4 && inside(mx, my, dock_x, DOCK_Y - 4, dock_w, DOCK_H + 4)) {
            for (int i = 0; i < NDOCK; i++) {
                const ditem_t *d = &dock[i];
                if (d->kind == I_SEP || !inside(mx, my, dock_x + d->x, DOCK_Y + (DOCK_H - TILE) / 2 - 2, TILE, TILE + 2)) continue;
                if (d->action == 15) office_launch();
                else if (d->action == 16) brave_launch();
                else if (d->action == 17) store_launch();
                else if (d->action == 18) hexo_launch();
                else if (d->action < 2) { wins[d->action].open = true; wins[d->action].desk = cur_desk; raise_win(d->action); }
                else if (slot_by_name(app_for(d->action)) >= 0) app_bring(slot_by_name(app_for(d->action)));   /* already running: bring it here */
                else if (!pending_launch) gui_launch_request(app_for(d->action), arg_for(d->action));
            }
        } else {
            for (int k = NWIN - 1; k >= 0; k--) {
                int id = order[k];
                win_t *wi = &wins[id];
                if (!visible(id) || !inside(mx, my, wi->x, wi->y, wi->w, wi->h)) continue;
                raise_win(id);
                if (inside(mx, my, wi->x + wi->w - 36, wi->y + 7, 24, 24)) {
                    if (wi->kind == 2) push_event_to(id - APP0, EV_CLOSE, 0, 0, 0);                    /* the app decides how to exit */
                    else wi->open = false;
                } else if (inside(mx, my, wi->x + wi->w - 64, wi->y + 7, 24, 24)) snap_toggle_max(id);
                else if (my < wi->y + TITLE_H) {
                    if (wi->snapped) {                                   /* dragging a snapped window restores its size under the pointer */
                        int rel = wi->w ? (mx - wi->x) * 1024 / wi->w : 0;
                        unsnap(id);
                        wi->x = mx - rel * wi->w / 1024;
                        wi->y = my - 12;
                    }
                    drag = id; drag_dx = mx - wi->x; drag_dy = my - wi->y;
                }
                else if (wi->kind == 2) {
                    last_rx = mx - wi->x; last_ry = my - wi->y - TITLE_H;
                    push_event_to(id - APP0, EV_MOUSE_DOWN, last_rx, last_ry, 1);
                    app_down_slot = id - APP0;
                }
                break;
            }
        }
    }
    if (released) {
        drag = -1;
        if (app_down_slot >= 0) { push_event_to(app_down_slot, EV_MOUSE_UP, last_rx, last_ry, 1); app_down_slot = -1; }
    }
    if (down && drag >= 0) {
        win_t *wi = &wins[drag];
        wi->x = mx - drag_dx; wi->y = my - drag_dy;
        if (wi->x < -wi->w + 60) wi->x = -wi->w + 60;
        if (wi->x > SCR_W - 60) wi->x = SCR_W - 60;
        if (wi->y < 48) wi->y = 48;
        if (wi->y > DOCK_Y - TITLE_H - 8) wi->y = DOCK_Y - TITLE_H - 8;
    }
}

/* v8.12+v24 dirty-rectangle compositor: tracks damaged screen regions (cursor, windows, dock, overlays, clock,
 * wallpaper/mode changes) and flips only those regions via gfx_flip_dirty(). When nothing changed, skips draw+flip. */
static dirty_t g_dirty;
static dirty_t g_mdirty;                                   /* damage caused only by the pointer moving (hover redraw), kept apart so it can be throttled */
static uint32_t last_scene_tick;
/* Pointer plane (like the hardware cursor of Windows/macOS): the back buffer never holds the arrow. Moving it only copies two tiny rectangles, so it stays smooth while the full scene redraws at its own pace. */
#define CUR_W 12
#define CUR_H 18
static bool cur_shown; static int cur_x, cur_y;
static void cursor_flip_rect(int x, int y) { dirty_t d; dirty_clear(&d); dirty_add(&d, x, y, CUR_W, CUR_H, scr_w, scr_h); gfx_flip_dirty(&d); }
static void cursor_update(int mx, int my, bool force) {
    if (cur_shown && !force && mx == cur_x && my == cur_y) return;
    if (cur_shown) cursor_flip_rect(cur_x, cur_y);          /* erase: copy the clean back buffer over the old arrow */
    uint32_t save[CUR_W * CUR_H];
    gfx_back_save(mx, my, CUR_W, CUR_H, save);
    draw_cursor(mx, my);
    cursor_flip_rect(mx, my);
    gfx_back_restore(mx, my, CUR_W, CUR_H, save);
    cur_shown = true; cur_x = mx; cur_y = my;
}
static bool g_full_dirty = true;
static uint32_t canvas_gen, seen_gen, seen_seq, prev_sec = 0xFFFFFFFFu;
static int seen_mx = -1, seen_my = -1; static uint8_t seen_b = 0xFF; static bool keys_seen;
static bool prev_context, prev_launcher, prev_panels;
static int prev_snap_win = -1, prev_desk = -1;
typedef struct { bool open; int x, y, w, h, desk; } win_snap_t;
static win_snap_t prev_wins[NWIN];
static int prev_order[NWIN];

void gui_invalidate_rect(int x, int y, int w, int h) {
    if (scr_w > 0 && scr_h > 0) dirty_add(&g_dirty, x, y, w, h, scr_w, scr_h);
}
void gui_mark_dirty(void) { canvas_gen++; g_full_dirty = true; }

/* one frame: input -> draw -> flip -> wait. Used by the idle desktop and by apps waiting for events. */
static void gui_frame(void) {
    uint64_t pt0 = perf_tsc();
    int mx, my; uint8_t b;
    mouse_get(&mx, &my, &b);
    bool down = b & 1;
    bool right_down = b & 2;
    if (right_down && !prev_right) handle_right_click(mx, my);
    prev_right = right_down;
    handle_mouse(mx, my, down && !prev_down, !down && prev_down, down);
    prev_down = down;
    while (keyboard_haschar()) {
        unsigned char c = (unsigned char)keyboard_getchar(); keys_seen = true;
        if ((c >= 0x84 && c < 0x90) || c >= 0xA0) {              /* Del/Home/End/PgUp/PgDn (0x84-0x88), F1-F12 (0xA0-0xAB): only external (Wayland) windows understand them */
            int t = top_visible(); if (!context_open && !launcher_open && !panels_is_open() && t >= APP0 && is_ext(t)) push_event_to(t - APP0, EV_KEY, c, 0, 0);
            continue;
        }
        if (context_open) { context_handle_key(c); continue; }
        if (c == HK_QUICK) { context_open = false; launcher_set(false); panels_open_page(PG_QUICK); continue; }
        if (c == HK_NOTIF) { context_open = false; launcher_set(false); panels_open_page(PG_NOTIF); continue; }
        if (c == HK_FILES) { context_open = false; launcher_set(false); panels_close(); ctx_run_files(); continue; }
        if (panels_is_open()) { if (c == HK_LAUNCHER) { panels_close(); launcher_set(true); } else panels_key(c); continue; }
        if (c == HK_LAUNCHER) { launcher_set(!launcher_open); continue; }
        if (launcher_open) { launcher_key(c); continue; }
        if (c == HK_DESK_PREV) { switch_desk(cur_desk - 1); continue; }
        if (c == HK_DESK_NEXT) { switch_desk(cur_desk + 1); continue; }
        if (c >= HK_SNAP_LEFT && c <= HK_SNAP_RESTORE) {                  /* window snapping hotkeys act on the focused window */
            int id = top_visible();
            if (id >= 0) {
                if (c == HK_SNAP_LEFT) snap_window(id, Z_LEFT);
                else if (c == HK_SNAP_RIGHT) snap_window(id, Z_RIGHT);
                else if (c == HK_SNAP_MAX) snap_window(id, Z_FULL);
                else unsnap(id);
            }
            continue;
        }
        { int t = top_visible(); if (t >= APP0) push_event_to(t - APP0, EV_KEY, c, 0, 0); else if (c == 27 && !any_app_open()) restart_req = true; }
    }
    snap_update(mx, my);
    for (int s = 0; s < NAPP; s++) {                                       /* hover: pointer position inside each app's client area */
        win_t *wh = &wins[APP0 + s]; if (!wh->open || !visible(APP0 + s)) continue;
        int rx = mx - wh->x, ry = my - wh->y - TITLE_H;
        if (!inside(rx, ry, 0, 0, wh->cw, wh->ch)) { rx = ry = -1; }
        if (rx == apps[s].rep_x && ry == apps[s].rep_y) continue;
        apps[s].rep_x = rx; apps[s].rep_y = ry; push_event_to(s, EV_MOUSE_MOVE, rx, ry, 0);
    }

    /* ---- Invalidation map: record every region that changed since the previous frame ---- */
    if (g_full_dirty || cur_desk != prev_desk) {
        gui_invalidate_rect(0, 0, scr_w, scr_h);
        g_full_dirty = false;
    }
    bool moved = (mx != seen_mx || my != seen_my);                       /* pointer moving: skip the idle sleep so the cursor follows the hand */
    if (mx != seen_mx || my != seen_my) {
        if (seen_mx >= 0) dirty_add(&g_mdirty, seen_mx - 2, seen_my - 2, 24, 28, scr_w, scr_h);
        dirty_add(&g_mdirty, mx - 2, my - 2, 24, 28, scr_w, scr_h);
        if (my >= DOCK_Y - 28 || seen_my >= DOCK_Y - 28) dirty_add(&g_mdirty, 0, DOCK_Y - 28, scr_w, scr_h - (DOCK_Y - 28), scr_w, scr_h);
    }
    if (b != seen_b || keys_seen) {
        gui_invalidate_rect(0, 0, scr_w, 36);
        gui_invalidate_rect(0, DOCK_Y - 28, scr_w, scr_h - (DOCK_Y - 28));
    }
    for (int i = 0; i < NWIN; i++) {
        bool v_now = wins[i].open && wins[i].desk == cur_desk;
        bool v_old = prev_wins[i].open && prev_wins[i].desk == prev_desk;
        bool z_chg = (order[i] != prev_order[i]);
        if (v_now != v_old || z_chg ||
            (v_now && (wins[i].x != prev_wins[i].x || wins[i].y != prev_wins[i].y ||
                       wins[i].w != prev_wins[i].w || wins[i].h != prev_wins[i].h))) {
            if (v_old) gui_invalidate_rect(prev_wins[i].x - 20, prev_wins[i].y - 20, prev_wins[i].w + 40, prev_wins[i].h + 40);
            if (v_now) gui_invalidate_rect(wins[i].x - 20, wins[i].y - 20, wins[i].w + 40, wins[i].h + 40);
        }
    }
    if (canvas_gen != seen_gen) {
        for (int s = 0; s < NAPP; s++) {
            win_t *wh = &wins[APP0 + s];
            if (wh->open && wh->desk == cur_desk) gui_invalidate_rect(wh->x - 4, wh->y - 4, wh->w + 8, wh->h + 8);
        }
    }
    bool p_open = panels_is_open();
    if (context_open || prev_context) gui_invalidate_rect(0, 0, scr_w, scr_h);
    static uint32_t lblink;                                                          /* launcher: full-screen repaint only when something on it can change */
    uint32_t blink = (uint32_t)timer_ticks() / 50u;
    bool lanim = launcher_open && (uint32_t)timer_ticks() - lopen_tick <= (uint32_t)timer_hz() / 5 + 2;
    bool lbusy = false;
#ifdef HOSTED
    lbusy = update_pending;                                                          /* the launcher polls the update check while drawing */
#endif
    if (launcher_open != prev_launcher || (launcher_open && (lanim || moved || keys_seen || b != seen_b || blink != lblink || lbusy || (uint32_t)(timer_ticks() / 100u) != prev_sec)))
        gui_invalidate_rect(0, 0, scr_w, scr_h);                                      /* the dim backdrop covers the whole screen */
    lblink = blink;
    if (p_open || prev_panels) gui_invalidate_rect(scr_w - 440, 0, 440, scr_h);
    if (snap_win >= 0 || prev_snap_win >= 0) gui_invalidate_rect(0, 0, scr_w, scr_h);
    if (notify_last_seq() != seen_seq) gui_invalidate_rect(scr_w - 380, 0, 380, 180);
    uint32_t now_sec = (uint32_t)(timer_ticks() / 100u);
    if (now_sec != prev_sec) {
        gui_invalidate_rect(0, 0, scr_w, 36);
        gui_invalidate_rect(scr_w / 2 - 170, 40, 340, 96);
        prev_sec = now_sec;
    }

    keys_seen = false; seen_mx = mx; seen_my = my; seen_b = b; seen_gen = canvas_gen; seen_seq = notify_last_seq();
    prev_context = context_open; prev_launcher = launcher_open; prev_panels = p_open;
    prev_snap_win = snap_win; prev_desk = cur_desk;
    for (int i = 0; i < NWIN; i++) {
        prev_wins[i] = (win_snap_t){ wins[i].open, wins[i].x, wins[i].y, wins[i].w, wins[i].h, wins[i].desk };
        prev_order[i] = order[i];
    }

    if (dirty_empty(&g_dirty)) {
        if (dirty_empty(&g_mdirty)) {
            perf_add(PERF_IDLE, 0);
            cursor_update(mx, my, false);
            timer_sleep_ms(10);
            return;
        }
        if (timer_ticks() - last_scene_tick < 3) { cursor_update(mx, my, false); return; }   /* pointer-only change: scene at ~30 fps at most; the arrow itself moves every frame */
    }
    for (int k = 0, n = dirty_count(&g_mdirty); k < n; k++) { drect_t r = dirty_get(&g_mdirty, k); dirty_add(&g_dirty, r.x, r.y, r.w, r.h, scr_w, scr_h); }
    dirty_clear(&g_mdirty);
    last_scene_tick = (uint32_t)timer_ticks();

    gfx_copy_to_back(wall);
    draw_widget();
    draw_topbar();
    for (int k = 0; k < NWIN; k++) if (visible(order[k])) draw_window(order[k], mx, my);
    draw_snap_overlay(mx, my);
    draw_dock(mx, my);
    panels_draw(mx, my);
    draw_launcher(mx, my);
    draw_context_menu(mx, my);
    gfx_flip_dirty(&g_dirty);
    dirty_clear(&g_dirty);
    cursor_update(mx, my, true);
    perf_add(PERF_FRAME, perf_tsc() - pt0);
    if (!moved) timer_sleep_ms(10);
}

bool gui_begin(void) {
    if (active) return true;
    if (!gfx_init_best()) return false;
    scr_w = (int)gfx_width(); scr_h = (int)gfx_height();
    if (!build_wallpaper()) { gfx_close(); return false; }
    memset(wins, 0, sizeof(wins));
    wins[0] = (win_t){ 40, 168, 370, 260, "System", 0, true, NULL, 0, 0, 0, 0, 0, 0, 0, false };
    wins[1] = (win_t){ 440, 168, 310, 260, "About SaarOS", 1, true, NULL, 0, 0, 0, 0, 0, 0, 0, false };
    memcpy(wins[0].title, "System", 7);
    memcpy(wins[1].title, "About SaarOS", 13);
    order[0] = 0; for (int i = 0; i < NAPP; i++) order[1 + i] = APP0 + i; order[NWIN - 1] = 1;
    memset(apps, 0, sizeof apps); memset(ev_head, 0, sizeof ev_head); memset(ev_tail, 0, sizeof ev_tail); app_down_slot = -1;
    drag = -1; pending_launch = NULL; restart_req = false; prev_down = prev_right = false; context_open = false;
    cur_desk = 0; snap_win = -1; launcher_open = false;
    for (int i = 0; i < NAPP; i++) apps[i].rep_x = apps[i].rep_y = -1;
    mouse_set_bounds(SCR_W, SCR_H); mouse_set_pos(SCR_W / 2, SCR_H / 2);
    while (keyboard_haschar()) keyboard_getchar();
    dirty_clear(&g_dirty); g_full_dirty = true; prev_sec = 0xFFFFFFFFu;
    seen_mx = -1; seen_my = -1; seen_b = 0xFF;
    active = true;
    notify_post("System", "Desktop started", fs_ready() ? "Disk mounted (SaarFS)." : "No formatted disk: files are not saved.");
    return true;
}
void gui_end(void) {
    for (int s = 0; s < NAPP; s++) app_slot_destroy(s);
    active = false;
    perf_report();
    for (uint32_t i = 0; wall && i < wall_frames; i++) pmm_free_frame((uint32_t)(uintptr_t)wall + i * 4096);
    for (uint32_t i = 0; wall_blur && i < wall_frames; i++) pmm_free_frame((uint32_t)(uintptr_t)wall_blur + i * 4096);
    for (uint32_t i = 0; wall_tmp && i < wall_frames; i++) pmm_free_frame((uint32_t)(uintptr_t)wall_tmp + i * 4096);
    wall = wall_blur = wall_tmp = NULL;
    gfx_close();
}
bool gui_active(void) { return active; }
void gui_render_once(void) { if (active) gui_frame(); }      /* one full frame (self-test) */

/* change the resolution while the desktop runs (Bochs/QEMU/VirtualBox adapter; the UEFI/GOP mode is fixed). On any failure the old mode, wallpaper and windows stay exactly as they were. */
bool gui_set_mode(int w, int h) {
    if (!active || w < 800 || h < 600) return false;
    if (w == scr_w && h == scr_h) return true;
    uint32_t *o_wall = wall, *o_blur = wall_blur, *o_tmp = wall_tmp, o_frames = wall_frames;
    int ow = scr_w, oh = scr_h;
    if (!gfx_set_mode((uint32_t)w, (uint32_t)h)) return false;
    scr_w = w; scr_h = h;
    if (!build_wallpaper()) {                                            /* out of memory for the new wallpaper: back to the old mode */
        wall = o_wall; wall_blur = o_blur; wall_tmp = o_tmp; wall_frames = o_frames; scr_w = ow; scr_h = oh;
        (void)gfx_set_mode((uint32_t)ow, (uint32_t)oh);
        return false;
    }
    for (uint32_t i = 0; o_wall && i < o_frames; i++) pmm_free_frame((uint32_t)(uintptr_t)o_wall + i * 4096);
    for (uint32_t i = 0; o_blur && i < o_frames; i++) pmm_free_frame((uint32_t)(uintptr_t)o_blur + i * 4096);
    for (uint32_t i = 0; o_tmp && i < o_frames; i++) pmm_free_frame((uint32_t)(uintptr_t)o_tmp + i * 4096);
    drag = -1; snap_win = -1; context_open = false; launcher_open = false; panels_close();
    for (int i = 0; i < NWIN; i++) {                                     /* every window back inside the new screen */
        if (!wins[i].open) continue;
        if (wins[i].snapped) unsnap(i);
        if (wins[i].x + wins[i].w > w) wins[i].x = w - wins[i].w;
        if (wins[i].y + wins[i].h > h - 12 - DOCK_H) wins[i].y = h - 12 - DOCK_H - wins[i].h;
        if (wins[i].x < 0) wins[i].x = 0;
        if (wins[i].y < 40) wins[i].y = 40;
    }
    int mx, my; uint8_t mb; mouse_get(&mx, &my, &mb);
    mouse_set_bounds(w, h); mouse_set_pos(mx < w ? mx : w - 1, my < h ? my : h - 1);
    g_full_dirty = true;
    return true;
}

/* selftest benchmark: N frames idle, N with launcher open, N with a panel open; serial [perf] lines per scenario */
void gui_bench(int n) {
    if (!gui_begin()) { kprintf("[bench] no gfx\n"); return; }
    perf_report();
    for (int i = 0; i < n; i++) gui_frame();
    kprintf("[bench] idle desktop:\n"); perf_report();
    launcher_set(true);
    for (int i = 0; i < n; i++) gui_frame();
    kprintf("[bench] launcher open:\n"); perf_report();
    launcher_set(false); panels_open_page(PG_QUICK);
    for (int i = 0; i < n; i++) gui_frame();
    kprintf("[bench] quick panel:\n"); perf_report();
    panels_close();
    for (int w = 1; w <= 3; w++) wallpaper_set(w);
    kprintf("[bench] 3 wallpaper switches (decode+scale+post+blur each):\n"); perf_report();
    wallpaper_set(0);
    gui_end();
}

int gui_app_window_create(int w, int h, const char *title) {
    int s = cur_slot();
    if (!active || wins[APP0 + s].open || w < 40 || h < 40 || w > 900 || h > 560) return -1;
    uint32_t *cv = kmalloc((size_t)w * (size_t)h * 4);
    if (!cv) return -1;
    for (int i = 0; i < w * h; i++) cv[i] = C_SURFACE;
    win_t *wi = &wins[APP0 + s];
    memset(wi, 0, sizeof(*wi));
    int off = s * 28;                                                    /* cascade so windows opened together do not hide each other completely */
    wi->x = GUI_APP_X + off + w > SCR_W - 8 ? SCR_W - 8 - w : GUI_APP_X + off; wi->y = GUI_APP_Y + off; wi->w = w; wi->h = h + TITLE_H; wi->kind = 2; wi->open = true; wi->desk = cur_desk;
    wi->canvas = cv; wi->cw = w; wi->ch = h;
    size_t n = strlen(title); if (n > 31) n = 31;
    memcpy(wi->title, title, n);
    raise_win(APP0 + s);
    ev_head[s] = ev_tail[s] = 0; if (app_down_slot == s) app_down_slot = -1; apps[s].rep_x = apps[s].rep_y = -1;
    return 0;
}

static void app_slot_destroy(int s) {
    ext_slot[s] = false;
    win_t *wi = &wins[APP0 + s];
    gfx_target(NULL, 0, 0);
    if (wi->canvas) kfree(wi->canvas);
    wi->canvas = NULL; wi->open = false; if (app_down_slot == s) app_down_slot = -1; apps[s].name = NULL; apps[s].pid = 0;
    ev_head[s] = ev_tail[s] = 0;
}
void gui_app_window_destroy(void) { app_slot_destroy(cur_slot()); }   /* legacy single-app path (selftest, `run`): slot 0 */

bool gui_app_target(bool on) {
    if (!on) { gfx_target(NULL, 0, 0); return true; }
    win_t *wi = &wins[APP0 + cur_slot()];
    if (!wi->canvas) return false;
    gfx_target(wi->canvas, (uint32_t)wi->cw, (uint32_t)wi->ch);
    return true;
}
uint32_t gui_app_pixel(int x, int y) {
    win_t *wi = &wins[APP0 + cur_slot()];
    return (wi->canvas && x >= 0 && y >= 0 && x < wi->cw && y < wi->ch) ? wi->canvas[y * wi->cw + x] : 0;
}

/* ---- external windows (hosted build: Wayland bridge). An app slot WITHOUT a process: the owner (wlhost.c) draws into the canvas
 * and drains the slot's event queue itself. Same window chrome, dock entry, focus, snapping and keys as native apps. ---- */
int gui_ext_max_w(void) { return scr_w - 16; }
int gui_ext_max_h(void) { return DOCK_Y - 44 - TITLE_H - 10; }          /* window sits at y=44 and ends above the dock */
int gui_ext_open(const char *name, const char *title, int w, int h) {
    if (!active || w < 16 || h < 16 || w > gui_ext_max_w() || h > gui_ext_max_h()) return -1;
    int s = slot_free(); if (s < 0) return -1;
    uint32_t *cv = kmalloc((size_t)w * (size_t)h * 4); if (!cv) return -1;
    for (int i = 0; i < w * h; i++) cv[i] = C_SURFACE;
    win_t *wi = &wins[APP0 + s]; memset(wi, 0, sizeof(*wi));
    int off = s * 28;
    wi->x = GUI_APP_X + off + w > SCR_W - 8 ? SCR_W - 8 - w : GUI_APP_X + off; if (wi->x < 0) wi->x = 0;
    wi->y = 44 + (off > 56 ? 56 : off); if (wi->y + h + TITLE_H > DOCK_Y - 6) wi->y = DOCK_Y - 6 - h - TITLE_H; if (wi->y < 40) wi->y = 40;
    wi->w = w; wi->h = h + TITLE_H; wi->kind = 2; wi->open = true; wi->desk = cur_desk;
    wi->canvas = cv; wi->cw = w; wi->ch = h;
    size_t n = strlen(title); if (n > 31) n = 31; memcpy(wi->title, title, n);
    apps[s].name = name; apps[s].pid = 0; apps[s].arg[0] = 0; ext_slot[s] = true; ext_req_w[s] = ext_req_h[s] = 0;
    raise_win(APP0 + s);
    ev_head[s] = ev_tail[s] = 0; if (app_down_slot == s) app_down_slot = -1; apps[s].rep_x = apps[s].rep_y = -1;
    canvas_gen++; return s;
}
bool gui_ext_resize(int s, int w, int h) {
    if (s < 0 || s >= NAPP || !wins[APP0 + s].open || w < 16 || h < 16 || w > gui_ext_max_w() || h > gui_ext_max_h()) return false;
    win_t *wi = &wins[APP0 + s];
    if (w == wi->cw && h == wi->ch) return true;
    uint32_t *cv = kmalloc((size_t)w * (size_t)h * 4); if (!cv) return false;
    for (int i = 0; i < w * h; i++) cv[i] = C_SURFACE;
    uint32_t *old = wi->canvas; wi->canvas = cv; wi->cw = w; wi->ch = h; wi->w = w; wi->h = h + TITLE_H;
    if (wi->x + wi->w > SCR_W) wi->x = SCR_W - wi->w;
    if (wi->x < 0) wi->x = 0;
    if (old) kfree(old);
    canvas_gen++; return true;
}
uint32_t *gui_ext_canvas(int s, int *w, int *h) {
    if (s < 0 || s >= NAPP || !wins[APP0 + s].open || !wins[APP0 + s].canvas) return NULL;
    if (w) *w = wins[APP0 + s].cw;
    if (h) *h = wins[APP0 + s].ch;
    return wins[APP0 + s].canvas;
}
void gui_ext_title(int s, const char *t) { if (s < 0 || s >= NAPP || !wins[APP0 + s].open) return; size_t n = strlen(t); if (n > 31) n = 31; memset(wins[APP0 + s].title, 0, 32); memcpy(wins[APP0 + s].title, t, n); canvas_gen++; }
bool gui_ext_event(int s, gui_event_t *e) { return s >= 0 && s < NAPP && pop_event_from(s, e); }
bool gui_ext_focused(int s) { return s >= 0 && s < NAPP && wins[APP0 + s].open && visible(APP0 + s) && top_visible() == APP0 + s; }
void gui_ext_dirty(void) { canvas_gen++; }
bool gui_ext_wanted(int s, int *w, int *h) { if (s < 0 || s >= NAPP || !ext_slot[s] || !ext_req_w[s]) return false; *w = ext_req_w[s]; *h = ext_req_h[s]; ext_req_w[s] = ext_req_h[s] = 0; return true; }
void gui_ext_close(int s) { if (s < 0 || s >= NAPP) return; ext_slot[s] = false; app_slot_destroy(s); canvas_gen++; }

/* Legacy path (boot context: selftest wintest, shell `run`): the app's own syscall drives desktop frames while it waits.
 * Native app processes (v8.14) never get here: they block in gui_native_event() and the desktop loop keeps running. */
bool gui_next_event(gui_event_t *e, bool block) {
    if (!active) return false;
    int s = cur_slot();
    if (proc_cur()) {                                                    /* process context: wait without driving frames */
        for (;;) {
            if (pop_event_from(s, e)) return true;
            if (!block) return false;
            proc_block_on(&apps[s]);
        }
    }
    for (;;) {
        if (pop_event_from(s, e)) return true;
        gui_frame();
        if (!block) return pop_event_from(s, e);
    }
}

/* ---------------- native app processes ---------------- */
static void native_launch(const char *name) {
    int s = slot_by_name(name);
    if (s >= 0) { app_bring(s); return; }
    s = slot_free();
    if (s < 0) { notify_post("System", "Too many apps open", "Close one to open another."); return; }
    memcpy(apps[s].arg, pending_arg, 32); memset(pending_arg, 0, 32);
    apps[s].name = name;
    int pid = usermode_spawn(name, s);
    if (pid < 0) { apps[s].name = NULL; notify_post("System", "App could not start", name); return; }
    apps[s].pid = pid;
    { int n = 0; for (int i = 0; i < NAPP; i++) if (apps[i].name) n++; kprintf("[gui] app '%s' started (pid %d, slot %d, %d app(s) running)\n", name, pid, s, n); }
}
static void native_reap(void) {
    int slot; uint32_t code; int pid;
    while (proc_native_reap(&slot, &code, &pid)) {
        vfs_reset_owner(pid);
        kprintf("[gui] app '%s' (pid %d) ended with code %u\n", apps[slot].name ? apps[slot].name : "?", pid, (unsigned)(code & 0xFFFFFFFFu));
        if ((code >> 16) == 0xDEAD) {
            char msg[64]; ksnprintf(msg, sizeof msg, "Stopped by exception %u. The desktop is unaffected.", code & 0xFFFF);
            kprintf("[kernel] app '%s' crashed (exception %u)\n", apps[slot].name ? apps[slot].name : "?", code & 0xFFFF);
            char ti[40]; ksnprintf(ti, sizeof ti, "%s stopped unexpectedly", apps[slot].name ? apps[slot].name : "app"); notify_post("System", ti, msg);
        }
        app_slot_destroy(slot);
    }
}

void gui_demo(void) {
    if (!gui_begin()) { kprintf("gui: no supported graphics card (need QEMU std-vga / VirtualBox)\n"); return; }
    proc_set_boot_driven(true);
    while (!restart_req) {
        gui_frame();
        if (pending_launch) { const char *name = pending_launch; pending_launch = NULL; native_launch(name); }
        proc_run_slice();                                                /* every runnable app gets one time slice per desktop frame */
        native_reap();
    }
    proc_kill_natives(); native_reap();
    proc_set_boot_driven(false);
    gui_end();
    system_reset();   /* emulators do not reliably restore text mode after VBE: restart cleanly */
}
