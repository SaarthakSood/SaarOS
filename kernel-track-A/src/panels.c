#include "system.h"
#include "theme.h"

/* Desktop system panels: tray + Quick Settings + detail pages (Network, Bluetooth, Sound, Display, Power, Storage, USB,
 * Notifications, Calendar). One frame, one set of controls. Every value comes from system.h services; a panel never
 * talks to hardware itself and never invents a value. Controls are registered in a hit list while drawing, so mouse and
 * keyboard (Tab / arrows / Enter / Esc) drive exactly the same actions. */

#define PW 336
#define PX ((int)gfx_width() - 12 - PW)
#define PY 48
#define MAXHIT 48
typedef struct { int x, y, w, h, id; } hit_t;
enum { A_NONE = 0, A_BACK, A_SETTINGS, A_NOTIF_CLEAR, A_CAL_PREV, A_CAL_NEXT, A_CAL_TODAY, A_FMT, A_TZ_MINUS, A_TZ_PLUS,
       A_FILES, A_NET_TOGGLE, A_NET_SCAN, A_PW_OK, A_PW_CANCEL, A_GOTO_NOTIF,
       A_TILE = 20, A_DISMISS = 100, A_AP = 200 };

static int page = -1;                         /* -1 = closed */
static bool direct;                           /* opened straight onto a page (tray / hotkey), not via the Quick Settings grid */
static bool kbd;                              /* keyboard focus ring visible */
static int focus;
static hit_t hits[MAXHIT];
static int nhits;
static int cal_y, cal_m, nscroll;
static int pw_ap = -1, pw_len;                 /* password dialog for access point index */
static char pw[40], pw_err[48];
static uint32_t toast_seq, toast_until;
static int hmx, hmy;
static int tray_hit(int mx, int my);

static const int page_h[PG_COUNT] = { 366, 326, 262, 262, 330, 346, 330, 268, 392, 424 };
static int page_height(int pg) { return pg == PG_NET && net_backend() ? 424 : page_h[pg]; }
static const char *const page_title[PG_COUNT] = { "Quick Settings", "Network", "Bluetooth", "Sound", "Display", "Battery and Power", "Storage", "USB devices", "Notifications", "Calendar" };
static const char *const mon_name[] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };

static bool in_(int px, int py, int x, int y, int w, int h) { return px >= x && px < x + w && py >= y && py < y + h; }
static uint32_t dot_col(svc_state_t s) { return s == SVC_OK ? T_SUCCESS : s == SVC_NO_DRIVER ? T_WARNING : T_FAINT; }

static void fit(char *dst, const char *src, int maxw, int face) {          /* elide to a pixel width */
    ksnprintf(dst, 64, "%s", src);
    int n = (int)strlen(dst);
    if (gfx_text_width(dst, face) <= maxw) return;
    while (n > 1 && gfx_text_width(dst, face) + gfx_text_width("...", face) > maxw) dst[--n] = 0;
    dst[n] = '.'; dst[n + 1] = '.'; dst[n + 2] = '.'; dst[n + 3] = 0;
}
static void fmt_kib(char *b, size_t n, uint32_t kib) {
    if (kib >= 1024 * 10) ksnprintf(b, n, "%u MiB", kib / 1024);
    else if (kib >= 1024) ksnprintf(b, n, "%u.%u MiB", kib / 1024, kib % 1024 * 10 / 1024);
    else ksnprintf(b, n, "%u KiB", kib);
}

/* ---- widgets (all register a hit rect) ---- */
static int reg(int x, int y, int w, int h, int id) {
    if (nhits < MAXHIT) { hits[nhits] = (hit_t){ x, y, w, h, id }; nhits++; return nhits - 1; }
    return -1;
}
static void focus_ring(int x, int y, int w, int h, int r, int idx) {
    if (kbd && idx == focus) gfx_rrect_ring(x - 2, y - 2, w + 4, h + 4, r + 2, 2, th_acc2, 255);
}
static void button(int x, int y, int w, int h, const char *label, int id, bool primary, bool danger) {
    int idx = reg(x, y, w, h, id);
    bool hv = in_(hmx, hmy, x, y, w, h);
    uint32_t bg = danger ? T_ERROR : primary ? th_acc : hv ? T_TILE_HOV : T_TILE;
    if ((primary || danger) && hv) bg = gfx_blend(bg, 0xFFFFFF, 40);
    gfx_rrect(x, y, w, h, T_R_CTRL, bg, 255, CORNER_ALL);
    uint32_t fg = danger ? RGB(0x14, 0x14, 0x1A) : primary ? th_on : T_TEXT;
    gfx_text_aa(x + (w - gfx_text_width(label, 1)) / 2, y + (h - 18) / 2, label, fg, 1);
    focus_ring(x, y, w, h, T_R_CTRL, idx);
}
static void card(int x, int y, int w, int h) { gfx_rrect(x, y, w, h, T_R_CARD, T_SURFACE2, 150, CORNER_ALL); gfx_rrect_ring(x, y, w, h, T_R_CARD, 1, 0xFFFFFF, 18); }
static void kv(int x, int y, int w, const char *k, const char *v, uint32_t vcol) {
    char t[64];
    gfx_text_aa(x, y, k, T_MUTED, 0);
    fit(t, v, w - gfx_text_width(k, 0) - 14, 1);
    gfx_text_aa(x + w - gfx_text_width(t, 1), y, t, vcol, 1);
}
static int note(int x, int y, int w, const char *s, uint32_t col) {       /* greedy word wrap; returns the height used */
    char line[96] = "", word[48], trial[96]; int ly = y, lines = 1;
    const char *p = s;
    while (*p) {
        int wl = 0;
        while (*p && *p != ' ' && wl < 47) word[wl++] = *p++;
        word[wl] = 0;
        while (*p == ' ') p++;
        if (line[0]) ksnprintf(trial, sizeof trial, "%s %s", line, word); else ksnprintf(trial, sizeof trial, "%s", word);
        if (line[0] && gfx_text_width(trial, 0) > w) { gfx_text_aa(x, ly, line, col, 0); ly += 18; lines++; ksnprintf(line, sizeof line, "%s", word); }
        else ksnprintf(line, sizeof line, "%s", trial);
    }
    if (line[0]) gfx_text_aa(x, ly, line, col, 0);
    return lines * 18;
}
static void header(int x, int y, const char *title, bool back) {
    if (back) {
        int idx = reg(x + 8, y + 8, 28, 28, A_BACK);
        bool hv = in_(hmx, hmy, x + 8, y + 8, 28, 28);
        gfx_rrect(x + 8, y + 8, 28, 28, 9, hv ? T_TILE_HOV : T_TILE, 255, CORNER_ALL);
        gfx_line(x + 23, y + 16, x + 17, y + 22, T_TEXT, 255); gfx_line(x + 17, y + 22, x + 23, y + 28, T_TEXT, 255);   /* chevron */
        gfx_line(x + 23, y + 17, x + 17, y + 23, T_TEXT, 160); gfx_line(x + 17, y + 23, x + 23, y + 29, T_TEXT, 160);
        focus_ring(x + 8, y + 8, 28, 28, 9, idx);
        gfx_text_aa(x + 46, y + 13, title, T_TEXT, 1);
    } else gfx_text_aa(x + 18, y + 13, title, T_TEXT, 1);
    gfx_rect(x + 14, y + 44, PW - 28, 1, T_BORDER);
}

/* ---- device list (Wi-Fi networks / Bluetooth devices): identical widget, different backend ---- */
static void signal_bars(int x, int y, int pct, uint32_t col) {
    for (int i = 0; i < 4; i++) gfx_rrect(x + i * 6, y + 12 - i * 4, 4, 4 + i * 4, 1, pct > i * 25 ? col : T_FAINT, pct > i * 25 ? 255 : 120, CORNER_ALL);
}

/* =========================== pages =========================== */
static const char *quick_status(int pg, svc_state_t *st, char *buf, size_t n) {
    svc_status_t s; svc_display_t d; svc_storage_t sd; *st = SVC_NO_DEVICE;
    switch (pg) {
    case PG_NET: {
        const net_ops_t *no = net_backend();
        if (no) { *st = SVC_OK; return no->enabled() ? "Wi-Fi on (test)" : "Wi-Fi off (test)"; }
        s = svc_wifi(); if (s.devices) { *st = SVC_NO_DRIVER; return "Wi-Fi: no driver"; }
        s = svc_ethernet(); *st = s.devices ? SVC_NO_DRIVER : SVC_NO_DEVICE; return s.devices ? "No driver" : "No adapter";
    }
    case PG_BT: *st = SVC_UNSUPPORTED; return "Not supported";
    case PG_SOUND: s = svc_audio(); *st = s.state; return s.devices ? "No driver" : "No device";
    case PG_DISPLAY: if (svc_display_info(0, &d)) { *st = SVC_OK; ksnprintf(buf, n, "%dx%d", d.w, d.h); return buf; } return "Unavailable";
    case PG_POWER: *st = SVC_NO_DRIVER; return "Battery unknown";
    case PG_STORAGE: svc_storage_info(0, &sd);
        if (!sd.present) return "No disk";
        if (!sd.mounted) { *st = SVC_NO_DRIVER; return "Not formatted"; }
        *st = SVC_OK; ksnprintf(buf, n, "%u of %u MiB used", sd.used_kib / 1024, sd.total_kib / 1024); return buf;
    case PG_USB: s = svc_usb(); *st = s.state; return s.devices ? "No driver" : "No controller";
    case PG_NOTIF: { int u = notify_unread(); *st = u ? SVC_OK : SVC_UNSUPPORTED;
        if (u) { ksnprintf(buf, n, "%d new", u); return buf; } return notify_count() ? "No new" : "None"; }
    }
    return "";
}
static void page_quick(int x, int y) {
    static const int order[8] = { PG_NET, PG_BT, PG_SOUND, PG_DISPLAY, PG_POWER, PG_STORAGE, PG_USB, PG_NOTIF };
    static const char *const label[8] = { "Network", "Bluetooth", "Sound", "Display", "Power", "Storage", "USB", "Notifications" };
    int tw = (PW - 36 - 8) / 2;
    for (int i = 0; i < 8; i++) {
        int tx = x + 18 + (i % 2) * (tw + 8), ty = y + 54 + (i / 2) * 58;
        int idx = reg(tx, ty, tw, 50, A_TILE + order[i]);
        bool hv = in_(hmx, hmy, tx, ty, tw, 50);
        char b[40], t[64]; svc_state_t st;
        const char *sub = quick_status(order[i], &st, b, sizeof b);
        gfx_rrect(tx, ty, tw, 50, T_R_CARD, hv ? T_TILE_HOV : T_TILE, hv ? 255 : 200, CORNER_ALL);
        gfx_rrect(tx + 12, ty + 12, 8, 8, 4, dot_col(st), 255, CORNER_ALL);
        gfx_text_aa(tx + 26, ty + 6, label[i], T_TEXT, 1);
        fit(t, sub, tw - 26, 0);
        gfx_text_aa(tx + 26, ty + 26, t, T_MUTED, 0);
        focus_ring(tx, ty, tw, 50, T_R_CARD, idx);
    }
    int by = y + 54 + 4 * 58 + 4;
    button(x + 18, by, 100, 34, "Settings", A_SETTINGS, true, false);
    button(x + 126, by, 100, 34, "Files", A_FILES, false, false);
    button(x + 234, by, 84, 34, "Calendar", A_TILE + PG_CAL, false, false);
}

static void page_net(int x, int y) {
    const net_ops_t *no = net_backend();
    int cy = y + 54;
    if (no && pw_ap >= 0) {                                        /* password entry */
        net_ap_t ap[8]; int n = no->scan(ap, 8);
        char t[64]; ksnprintf(t, sizeof t, "Connect to %s", pw_ap < n ? ap[pw_ap].ssid : "network");
        gfx_text_aa(x + 18, cy, t, T_TEXT, 1);
        gfx_text_aa(x + 18, cy + 26, "Password", T_MUTED, 0);
        gfx_rrect(x + 18, cy + 48, PW - 36, 36, T_R_CTRL, T_PAPER, 255, CORNER_ALL);
        gfx_rrect_ring(x + 18, cy + 48, PW - 36, 36, T_R_CTRL, 1, th_acc, 200);
        char dots[40]; int k = 0; for (; k < pw_len && k < 38; k++) dots[k] = '*'; dots[k] = 0;
        gfx_text_aa(x + 30, cy + 57, dots, T_TEXT, 1);
        if ((timer_ticks() / 50) & 1) gfx_rect(x + 31 + gfx_text_width(dots, 1), cy + 56, 2, 18, th_acc2);
        if (pw_err[0]) gfx_text_aa(x + 18, cy + 94, pw_err, T_ERROR, 0);
        button(x + 18, cy + 124, 140, 36, "Connect", A_PW_OK, true, false);
        button(x + 166, cy + 124, 100, 36, "Cancel", A_PW_CANCEL, false, false);
        return;
    }
    card(x + 18, cy, PW - 36, 78);
    svc_status_t w = svc_wifi();
    if (no) {
        kv(x + 30, cy + 10, PW - 60, "Wi-Fi", no->enabled() ? "On" : "Off", T_TEXT);
        kv(x + 30, cy + 34, PW - 60, "Status", "Test backend (not real)", T_WARNING);
    } else {
        kv(x + 30, cy + 10, PW - 60, "Wi-Fi", "Not available", T_WARNING);
        kv(x + 30, cy + 34, PW - 60, "Adapter", w.devices ? w.name : "none found", T_TEXT);
        note(x + 30, cy + 54, PW - 60, w.reason, T_FAINT);
    }
    cy += 90;
    if (no) {
        button(x + 18, cy, 110, 32, no->enabled() ? "Turn off" : "Turn on", A_NET_TOGGLE, false, false);
        button(x + 136, cy, 110, 32, "Rescan", A_NET_SCAN, false, false);
        cy += 42;
        net_ap_t ap[8]; int n = no->scan(ap, 8);
        for (int i = 0; i < n && i < 4; i++, cy += 40) {
            int idx = reg(x + 18, cy, PW - 36, 36, A_AP + i);
            bool hv = in_(hmx, hmy, x + 18, cy, PW - 36, 36);
            gfx_rrect(x + 18, cy, PW - 36, 36, T_R_CARD, hv ? T_TILE_HOV : T_TILE, 200, CORNER_ALL);
            signal_bars(x + 30, cy + 10, ap[i].signal, ap[i].connected ? T_SUCCESS : T_TEXT);
            gfx_text_aa(x + 62, cy + 9, ap[i].ssid, T_TEXT, ap[i].connected ? 1 : 0);
            const char *st = ap[i].connected ? "Connected" : ap[i].secured ? "Secured" : "Open";
            gfx_text_aa(x + PW - 30 - gfx_text_width(st, 0), cy + 9, st, ap[i].connected ? T_SUCCESS : T_MUTED, 0);
            focus_ring(x + 18, cy, PW - 36, 36, T_R_CARD, idx);
        }
    } else {
        svc_status_t e = svc_ethernet();
        card(x + 18, cy, PW - 36, 86);
        kv(x + 30, cy + 10, PW - 60, "Wired", e.devices ? "Driver missing" : "No adapter", e.devices ? T_WARNING : T_MUTED);
        kv(x + 30, cy + 34, PW - 60, "Adapter", e.devices ? e.name : "none found", T_TEXT);
        kv(x + 30, cy + 58, PW - 60, "Connected to", "Nothing", T_MUTED);
        cy += 90;
    }
    button(x + 18, y + page_height(PG_NET) - 52, 150, 34, "Network settings", A_SETTINGS, false, false);
}
static void page_bt(int x, int y) {
    int cy = y + 54;
    card(x + 18, cy, PW - 36, 100);
    svc_status_t b = svc_bluetooth();
    kv(x + 30, cy + 10, PW - 60, "Bluetooth", "Not supported", T_WARNING);
    kv(x + 30, cy + 34, PW - 60, "Paired devices", "none", T_MUTED);
    kv(x + 30, cy + 58, PW - 60, "Discovery", "unavailable", T_MUTED);
    note(x + 18, cy + 112, PW - 36, b.reason, T_FAINT);
    button(x + 18, y + page_h[PG_BT] - 52, 160, 34, "Bluetooth settings", A_SETTINGS, false, false);
}
static void page_sound(int x, int y) {
    int cy = y + 54; svc_status_t a = svc_audio();
    card(x + 18, cy, PW - 36, 100);
    kv(x + 30, cy + 10, PW - 60, "Audio device", a.devices ? a.name : "none found", a.devices ? T_TEXT : T_MUTED);
    kv(x + 30, cy + 34, PW - 60, "Output", "unavailable", T_MUTED);
    kv(x + 30, cy + 58, PW - 60, "Input", "unavailable", T_MUTED);
    note(x + 18, cy + 112, PW - 36, "Volume and device selection appear here when an audio driver exists.", T_FAINT);
    button(x + 18, y + page_h[PG_SOUND] - 52, 130, 34, "Sound settings", A_SETTINGS, false, false);
}
static void page_display(int x, int y) {
    int cy = y + 54; svc_display_t d; char b[48];
    card(x + 18, cy, PW - 36, 158);
    if (svc_display_info(0, &d)) {
        ksnprintf(b, sizeof b, "%d x %d, %d-bit", d.w, d.h, d.bpp);
        kv(x + 30, cy + 10, PW - 60, "Resolution", b, T_TEXT);
        kv(x + 30, cy + 34, PW - 60, "Adapter", d.adapter, T_TEXT);
        kv(x + 30, cy + 58, PW - 60, "Refresh rate", d.refresh_known ? "known" : "not reported", T_MUTED);
        ksnprintf(b, sizeof b, "%d%% (fixed)", d.scale_pct);
        kv(x + 30, cy + 82, PW - 60, "Scaling", b, T_TEXT);
        kv(x + 30, cy + 106, PW - 60, "Brightness", d.brightness_supported ? "adjustable" : "not supported", T_MUTED);
    }
    ksnprintf(b, sizeof b, "%d", svc_display_count());
    kv(x + 30, cy + 130, PW - 60, "Displays", b, T_TEXT);
    note(x + 18, cy + 170, PW - 36, "Changing the mode needs a display driver (not built yet).", T_FAINT);
    button(x + 18, y + page_h[PG_DISPLAY] - 52, 140, 34, "Display settings", A_SETTINGS, false, false);
}
static void page_power(int x, int y) {
    int cy = y + 54; svc_battery_t b = svc_battery();
    card(x + 18, cy, PW - 36, 56);
    kv(x + 30, cy + 10, PW - 60, "Battery", b.percent >= 0 ? "present" : "unknown", T_WARNING);
    note(x + 18, cy + 66, PW - 36, b.reason, T_FAINT);
    int by = cy + 122;
    note(x + 18, by - 6, PW - 36, "Sleep, restart and shut down are in the start menu.", T_MUTED);
    button(x + 18, y + page_h[PG_POWER] - 52, 130, 34, "Power settings", A_SETTINGS, false, false);
}
static void page_storage(int x, int y) {
    int cy = y + 54;
    for (int i = 0; i < 2; i++) {
        svc_storage_t s; char a[48], t[64], b[24], c[24];
        svc_storage_info(i, &s);
        card(x + 18, cy, PW - 36, 82);
        gfx_text_aa(x + 30, cy + 8, s.name, T_TEXT, 1);
        const char *st = !s.present ? "Not present" : !s.mounted ? "Not formatted" : s.is_volatile ? "Mounted, cleared on restart" : "Mounted";
        gfx_text_aa(x + 30, cy + 28, st, s.mounted ? T_SUCCESS : T_WARNING, 0);
        if (s.mounted) {
            int pct = s.total_kib ? (int)(s.used_kib * 100ull / s.total_kib) : 0;
            gfx_rrect(x + 30, cy + 52, PW - 60, 8, 4, T_TILE, 255, CORNER_ALL);
            if (pct > 0) gfx_rrect(x + 30, cy + 52, (PW - 60) * pct / 100 < 8 ? 8 : (PW - 60) * pct / 100, 8, 4, pct > 85 ? T_WARNING : th_acc, 255, CORNER_ALL);
            fmt_kib(b, sizeof b, s.used_kib); fmt_kib(c, sizeof c, s.total_kib);
            ksnprintf(a, sizeof a, "%s of %s", b, c);
            gfx_text_aa(x + 30, cy + 62, a, T_MUTED, 0);
        } else if (s.present) gfx_text_aa(x + 30, cy + 52, "Format it from the shell: format yes", T_FAINT, 0);
        (void)t;
        cy += 90;
    }
    char b[48]; fmt_kib(b, sizeof b, (trash_bytes() + 1023) / 1024);
    char t2[64]; ksnprintf(t2, sizeof t2, "%d item%s, %s", trash_count(), trash_count() == 1 ? "" : "s", b);
    kv(x + 18, cy + 2, PW - 36, "Trash", t2, T_TEXT);
    button(x + 18, y + page_h[PG_STORAGE] - 52, 130, 34, "Open Files", A_FILES, true, false);
}
static void page_usb(int x, int y) {
    int cy = y + 54; svc_status_t u = svc_usb();
    card(x + 18, cy, PW - 36, 78);
    kv(x + 30, cy + 10, PW - 60, "Controllers", u.devices ? "found" : "none", u.devices ? T_TEXT : T_MUTED);
    kv(x + 30, cy + 34, PW - 60, "Controller", u.devices ? u.name : "none found", T_TEXT);
    kv(x + 30, cy + 58, PW - 60, "Connected devices", "cannot be listed", T_WARNING);
    note(x + 18, cy + 90, PW - 36, u.reason, T_FAINT);
    note(x + 18, cy + 134, PW - 36, "Safe removal appears here once a USB driver exists.", T_FAINT);
}

static void page_notif(int x, int y) {
    int n = notify_count(), cy = y + 54;
    if (!n) {
        gfx_rrect(x + PW / 2 - 28, cy + 70, 56, 56, 28, T_TILE, 255, CORNER_ALL);
        gfx_rrect(x + PW / 2 - 12, cy + 86, 24, 20, 8, T_FAINT, 255, CORNER_ALL);
        gfx_rrect(x + PW / 2 - 4, cy + 106, 8, 6, 3, T_FAINT, 255, CORNER_ALL);
        gfx_text_aa(x + (PW - gfx_text_width("You're all caught up", 1)) / 2, cy + 140, "You're all caught up", T_TEXT, 1);
        gfx_text_aa(x + (PW - gfx_text_width("New notifications will appear here.", 0)) / 2, cy + 162, "New notifications will appear here.", T_MUTED, 0);
        return;
    }
    if (nscroll > n - 1) nscroll = n - 1;
    if (nscroll < 0) nscroll = 0;
    char prev[16] = "";
    int shown = 0;
    for (int i = nscroll; i < n && cy < y + page_h[PG_NOTIF] - 96; i++) {
        notif_t nn; notify_get(i, &nn);
        if (strcmp(prev, nn.app)) { char an[16]; ksnprintf(an, sizeof an, "%s", nn.app); if (an[0] >= 'a' && an[0] <= 'z') an[0] = (char)(an[0] - 32); gfx_text_aa(x + 22, cy, an, T_MUTED, 1); cy += 22; ksnprintf(prev, sizeof prev, "%s", nn.app); }
        int idx = reg(x + PW - 52, cy + 4, 28, 28, A_DISMISS + i);
        gfx_rrect(x + 18, cy, PW - 36, 50, T_R_CARD, T_TILE, 200, CORNER_ALL);
        char t[64]; fit(t, nn.title, PW - 36 - 90, 1);
        gfx_text_aa(x + 30, cy + 6, t, T_TEXT, 1);
        fit(t, nn.body, PW - 36 - 60, 0);
        gfx_text_aa(x + 30, cy + 26, t, T_MUTED, 0);
        char tm[12]; ksnprintf(tm, sizeof tm, "%02u:%02u", (nn.when >> 6) & 31, nn.when & 63);
        if (nn.when) gfx_text_aa(x + PW - 62 - gfx_text_width(tm, 0), cy + 6, tm, T_FAINT, 0);
        bool hv = in_(hmx, hmy, x + PW - 52, cy + 4, 28, 28);                   /* dismiss */
        gfx_rrect(x + PW - 52, cy + 4, 28, 28, 9, hv ? T_ERROR : T_TILE_HOV, hv ? 255 : 0, CORNER_ALL);
        gfx_line(x + PW - 44, cy + 12, x + PW - 32, cy + 24, hv ? RGB(20, 20, 26) : T_MUTED, 255);
        gfx_line(x + PW - 32, cy + 12, x + PW - 44, cy + 24, hv ? RGB(20, 20, 26) : T_MUTED, 255);
        focus_ring(x + PW - 52, cy + 4, 28, 28, 9, idx);
        cy += 56; shown++;
    }
    if (nscroll + shown < n) gfx_text_aa(x + 22, y + page_h[PG_NOTIF] - 88, "More below (Down arrow)", T_FAINT, 0);
    button(x + 18, y + page_h[PG_NOTIF] - 52, 120, 34, "Clear all", A_NOTIF_CLEAR, false, false);
}

static void page_cal(int x, int y) {
    int cy = y + 52; clock_t_ c; char b[40];
    bool have = clock_now(&c);
    if (cal_y == 0) { if (have) { cal_y = c.y; cal_m = c.mo; } else { cal_y = 2026; cal_m = 1; } }
    if (have) { clock_fmt_time(b, sizeof b, &c); gfx_text_aa(x + 18, cy, b, T_TEXT, 2); }
    else gfx_text_aa(x + 18, cy, "Clock unavailable", T_MUTED, 1);
    cy += 34;
    int mid = cy;
    ksnprintf(b, sizeof b, "%s %d", mon_name[cal_m - 1], cal_y);
    gfx_text_aa(x + 18, mid + 6, b, T_TEXT, 1);
    button(x + PW - 18 - 28 - 4 - 28 - 4 - 56, mid, 56, 28, "Today", A_CAL_TODAY, false, false);
    button(x + PW - 18 - 28 - 4 - 28, mid, 28, 28, "<", A_CAL_PREV, false, false);
    button(x + PW - 18 - 28, mid, 28, 28, ">", A_CAL_NEXT, false, false);
    cy = mid + 36;
    static const char *const wd[7] = { "S", "M", "T", "W", "T", "F", "S" };
    int cw = (PW - 36) / 7;
    for (int i = 0; i < 7; i++) gfx_text_aa(x + 18 + i * cw + (cw - gfx_text_width(wd[i], 0)) / 2, cy, wd[i], T_FAINT, 0);
    cy += 22;
    int first = weekday_of_date(cal_y, cal_m, 1), dm = days_in_month(cal_y, cal_m);
    for (int d = 1; d <= dm; d++) {
        int cell = first + d - 1, cx = x + 18 + (cell % 7) * cw, ry = cy + (cell / 7) * 26;
        char n[4]; ksnprintf(n, sizeof n, "%d", d);
        bool today = have && c.y == cal_y && c.mo == cal_m && c.d == d;
        if (today) gfx_rrect(cx + 2, ry - 2, cw - 4, 24, 12, th_acc, 255, CORNER_ALL);
        gfx_text_aa(cx + (cw - gfx_text_width(n, today ? 1 : 0)) / 2, ry, n, today ? th_on : T_TEXT, today ? 1 : 0);
    }
    int by = y + page_h[PG_CAL] - 108;
    gfx_rect(x + 14, by - 6, PW - 28, 1, T_BORDER);
    kv(x + 18, by, PW - 36, "Time format", pref_24h() ? "24-hour" : "12-hour", T_TEXT);
    button(x + PW - 18 - 74, by - 4, 74, 26, "Switch", A_FMT, false, false);
    int tz = pref_tz_minutes();
    ksnprintf(b, sizeof b, "UTC%c%d:%02d", tz < 0 ? '-' : '+', (tz < 0 ? -tz : tz) / 60, (tz < 0 ? -tz : tz) % 60);
    gfx_text_aa(x + 18, by + 30, "Clock offset", T_MUTED, 0);
    gfx_text_aa(x + 18 + 100, by + 30, b, T_TEXT, 1);
    button(x + PW - 18 - 56 - 4 - 28 + 0, by + 26, 28, 26, "-", A_TZ_MINUS, false, false);
    button(x + PW - 18 - 28, by + 26, 28, 26, "+", A_TZ_PLUS, false, false);
    ksnprintf(b, sizeof b, "Notifications (%d)", notify_count());
    button(x + 18, by + 60, 160, 32, b, A_GOTO_NOTIF, false, false);
    if (!pref_persisted()) gfx_text_aa(x + 190, by + 66, "Not saved (no disk)", T_WARNING, 0);
}

/* =========================== frame, input =========================== */
static void open_settings(void) { gui_launch_request("settings", page == PG_NET ? "network" : page == PG_BT ? "bluetooth" : page == PG_SOUND ? "sound" : page == PG_DISPLAY ? "display" : page == PG_POWER ? "power" : "system"); panels_close(); }

static void go(int pg) { page = pg; focus = 0; nscroll = 0; pw_ap = -1; pw_len = 0; pw[0] = 0; pw_err[0] = 0; if (pg == PG_NOTIF) notify_mark_all_read(); if (pg == PG_CAL) cal_y = 0; }
void panels_open_page(int pg) {
    if (pg < 0 || pg >= PG_COUNT) return;
    if (page == pg) { panels_close(); return; }
    direct = pg != PG_QUICK; kbd = false; go(pg);
}
void panels_close(void) { page = -1; pw_ap = -1; }
bool panels_is_open(void) { return page >= 0; }

static void activate(int id) {
    if (id >= A_TILE && id < A_TILE + PG_COUNT) { direct = false; go(id - A_TILE); return; }
    if (id >= A_DISMISS && id < A_AP) { notify_dismiss(id - A_DISMISS); return; }
    if (id >= A_AP) {
        const net_ops_t *no = net_backend(); net_ap_t ap[8];
        int n = no ? no->scan(ap, 8) : 0, i = id - A_AP;
        if (i >= n) return;
        if (ap[i].connected) { no->disconnect(); return; }
        if (ap[i].secured) { pw_ap = i; pw_len = 0; pw[0] = 0; pw_err[0] = 0; focus = 0; kbd = true; }
        else no->connect(ap[i].ssid, "");
        return;
    }
    switch (id) {
    case A_BACK: direct = false; go(PG_QUICK); break;
    case A_SETTINGS: open_settings(); break;
    case A_FILES: panels_close(); gui_launch_request("files", ""); break;
    case A_NOTIF_CLEAR: notify_clear(); break;
    case A_GOTO_NOTIF: go(PG_NOTIF); break;
    case A_CAL_PREV: if (--cal_m < 1) { cal_m = 12; cal_y--; } break;
    case A_CAL_NEXT: if (++cal_m > 12) { cal_m = 1; cal_y++; } break;
    case A_CAL_TODAY: cal_y = 0; break;
    case A_FMT: pref_set_24h(!pref_24h()); break;
    case A_TZ_MINUS: pref_set_tz_minutes(pref_tz_minutes() - 30); break;
    case A_TZ_PLUS: pref_set_tz_minutes(pref_tz_minutes() + 30); break;
    case A_NET_TOGGLE: { const net_ops_t *no = net_backend(); if (no) no->set_enabled(!no->enabled()); break; }
    case A_NET_SCAN: break;
    case A_PW_CANCEL: pw_ap = -1; break;
    case A_PW_OK: {
        const net_ops_t *no = net_backend(); net_ap_t ap[8];
        int n = no ? no->scan(ap, 8) : 0;
        if (pw_ap >= 0 && pw_ap < n) {
            if (no->connect(ap[pw_ap].ssid, pw) == 0) { pw_ap = -1; }
            else ksnprintf(pw_err, sizeof pw_err, "Could not connect. Check the password.");
        }
        break;
    }
    }
}

bool panels_click(int mx, int my) {
    int th = tray_hit(mx, my);
    if (th >= 0) { panels_open_page(th); return true; }
    if (page < 0) return false;
    int ph = page_height(page);
    if (!in_(mx, my, PX, PY, PW, ph)) { panels_close(); return true; }
    kbd = false;
    for (int i = nhits - 1; i >= 0; i--)
        if (in_(mx, my, hits[i].x, hits[i].y, hits[i].w, hits[i].h)) { activate(hits[i].id); return true; }
    return true;
}
bool panels_key(unsigned char c) {
    if (page < 0) return false;
    if (pw_ap >= 0) {                                                /* typing a password */
        if (c == 27) { pw_ap = -1; return true; }
        if (c == '\n') { activate(A_PW_OK); return true; }
        if (c == '\b') { if (pw_len) pw[--pw_len] = 0; return true; }
        if (c >= 32 && c < 127 && pw_len < 38) { pw[pw_len++] = (char)c; pw[pw_len] = 0; }
        return true;
    }
    kbd = true;
    if (c == 27) { if (page == PG_QUICK || direct) panels_close(); else go(PG_QUICK); return true; }
    if (c == '\b' && page != PG_QUICK) { go(PG_QUICK); direct = false; return true; }
    if (page == PG_NOTIF && (c == KEY_UP || c == KEY_DOWN)) { nscroll += c == KEY_DOWN ? 1 : -1; if (nscroll < 0) nscroll = 0; return true; }
    if (page == PG_NOTIF && c == KEY_HOME) { nscroll = 0; return true; }
    if (c == KEY_HOME) { focus = 0; return true; }
    if (c == KEY_END) { if (nhits > 0) focus = nhits - 1; return true; }
    int step = (page == PG_QUICK && (c == KEY_UP || c == KEY_DOWN)) ? 2 : 1;
    if (c == KEY_RIGHT || c == KEY_DOWN || c == '\t') focus = nhits ? (focus + step) % nhits : 0;
    else if (c == KEY_LEFT || c == KEY_UP) focus = nhits ? (focus + nhits - step % nhits) % nhits : 0;
    else if (c == '\n' || c == ' ') { if (focus >= 0 && focus < nhits) activate(hits[focus].id); }
    if (nhits && focus >= nhits) focus = nhits - 1;
    return true;
}

void panels_draw(int mx, int my) {
    hmx = mx; hmy = my;
    /* toast for the newest notification, only while no panel is open */
    if (page < 0) {
        uint32_t sq = notify_last_seq();
        notif_t nn;
        if (sq != toast_seq && notify_get(0, &nn)) { toast_seq = sq; toast_until = timer_ticks() + 400; }
        if (timer_ticks() < toast_until && notify_get(0, &nn)) {
            int w = 290, x = (int)gfx_width() - 12 - w, y = 52; char t[64];
            gfx_shadow(x, y, w, 54, 14, 6, 14, 130);
            gui_glass(x, y, w, 54, 14, (theme_light() ? RGB(0xF4, 0xF4, 0xFA) : RGB(0x0A, 0x0B, 0x11)), 205, 52);
            gfx_rrect(x + 12, y + 14, 4, 26, 2, th_acc, 255, CORNER_ALL);
            fit(t, nn.app, w - 40, 0); if (t[0] >= 'a' && t[0] <= 'z') t[0] = (char)(t[0] - 32); gfx_text_aa(x + 26, y + 5, t, T_MUTED, 0);
            fit(t, nn.title, w - 40, 1); gfx_text_aa(x + 26, y + 26, t, T_TEXT, 1);
        }
        nhits = 0;
        return;
    }
    toast_seq = notify_last_seq();
    nhits = 0;
    int ph = page_height(page);
    gfx_shadow(PX, PY, PW, ph, 18, 12, 24, 150);
    gui_glass(PX, PY, PW, ph, 18, (theme_light() ? RGB(0xF4, 0xF4, 0xFA) : RGB(0x0A, 0x0B, 0x11)), 215, 52);
    header(PX, PY, page_title[page], page != PG_QUICK);
    switch (page) {
    case PG_QUICK: page_quick(PX, PY); break;
    case PG_NET: page_net(PX, PY); break;
    case PG_BT: page_bt(PX, PY); break;
    case PG_SOUND: page_sound(PX, PY); break;
    case PG_DISPLAY: page_display(PX, PY); break;
    case PG_POWER: page_power(PX, PY); break;
    case PG_STORAGE: page_storage(PX, PY); break;
    case PG_USB: page_usb(PX, PY); break;
    case PG_NOTIF: page_notif(PX, PY); break;
    case PG_CAL: page_cal(PX, PY); break;
    }
    if (page == PG_QUICK) gfx_text_aa(PX + 18, PY + ph - 26, "Alt+Q  Quick Settings    Alt+N  Notifications", T_FAINT, 0);
    if (focus >= nhits) focus = nhits ? nhits - 1 : 0;
}

/* =========================== tray =========================== */
#define TRAY_N 4
#define TRAY_CELL 28
static int tray_x, tray_y;
static const int tray_page[TRAY_N] = { PG_NET, PG_SOUND, PG_POWER, PG_NOTIF };
int panels_tray_width(void) { return TRAY_N * TRAY_CELL + 14; }
static int tray_hit(int mx, int my) {
    if (!in_(mx, my, tray_x, tray_y, panels_tray_width(), 30)) return -1;
    int i = (mx - tray_x - 7) / TRAY_CELL;
    return i >= 0 && i < TRAY_N ? tray_page[i] : -1;
}
void panels_draw_tray(int right_x, int y) {
    int w = panels_tray_width(); tray_x = right_x - w; tray_y = y;
    gui_glass(tray_x, y, w, 30, 15, (theme_light() ? RGB(0xF4, 0xF4, 0xFA) : RGB(0x0A, 0x0B, 0x11)), 150, 40);
    for (int i = 0; i < TRAY_N; i++) {
        int cx = tray_x + 7 + i * TRAY_CELL + TRAY_CELL / 2, cy = y + 15;
        bool open = page == tray_page[i];
        if (open) gfx_rrect(cx - 13, y + 3, 26, 24, 12, th_acc, 90, CORNER_ALL);
        switch (i) {
        case 0: {                                                   /* network: signal bars, dim + slash when nothing works */
            const net_ops_t *no = net_backend();
            bool up = no && no->enabled();
            uint32_t col = up ? T_TEXT : T_FAINT;
            for (int k = 0; k < 3; k++) gfx_rrect(cx - 8 + k * 6, cy + 5 - k * 4, 4, 3 + k * 4, 1, col, 255, CORNER_ALL);
            if (!up) gfx_line(cx - 9, cy + 7, cx + 9, cy - 7, T_FAINT, 255);
            break; }
        case 1: {                                                   /* sound: speaker */
            bool up = svc_audio().state == SVC_OK;
            uint32_t col = up ? T_TEXT : T_FAINT;
            gfx_rrect(cx - 8, cy - 3, 5, 6, 1, col, 255, CORNER_ALL);
            gfx_line(cx - 3, cy - 3, cx + 2, cy - 7, col, 255); gfx_line(cx - 3, cy + 3, cx + 2, cy + 7, col, 255); gfx_rect(cx + 2, cy - 7, 2, 14, col);
            if (!up) gfx_line(cx - 9, cy + 7, cx + 9, cy - 7, T_FAINT, 255);
            break; }
        case 2: {                                                   /* power: battery outline, dim = unknown */
            svc_battery_t b = svc_battery();
            uint32_t col = b.state == SVC_OK ? T_TEXT : T_FAINT;
            gfx_rrect_ring(cx - 9, cy - 5, 16, 10, 2, 1, col, 255);
            gfx_rect(cx + 8, cy - 2, 2, 4, col);
            break; }
        case 3: {                                                   /* notifications: bell + unread badge */
            int u = notify_unread();
            uint32_t col = u ? T_TEXT : T_MUTED;
            gfx_rrect(cx - 6, cy - 6, 12, 11, 5, col, 255, CORNER_ALL);
            gfx_rect(cx - 8, cy + 3, 16, 2, col); gfx_rrect(cx - 2, cy + 6, 4, 3, 1, col, 255, CORNER_ALL);
            if (u) { gfx_rrect(cx + 2, cy - 11, 12, 12, 6, T_ERROR, 255, CORNER_ALL); char n[4]; ksnprintf(n, sizeof n, "%d", u > 9 ? 9 : u); gfx_text_aa(cx + 8 - gfx_text_width(n, 0) / 2, cy - 12, n, RGB(0x14, 0x14, 0x1A), 0); }
            break; }
        }
    }
}
