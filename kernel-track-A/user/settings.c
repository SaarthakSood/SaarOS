#include "ui.h"
#include "settings_icons.h"
/* Settings: the central configuration hub. Every page shows what the kernel really reports (system services via SYS_SVC) and
 * only offers controls that actually change system state. Controls that need a driver are absent, with the reason stated. */
#define W 640
#define H 420
#define SB_W 188
#define CX (SB_W + 16)
#define CW (W - SB_W - 32)

enum { P_SYSTEM, P_APPEARANCE, P_PERSONAL, P_NETWORK, P_BT, P_SOUND, P_DISPLAY, P_POWER, P_STORAGE, P_NOTIF, P_TIME, P_INPUT, P_ACCOUNTS, P_APPS, P_COUNT };
static const char *const names[P_COUNT] = { "System Info", "Appearance", "Personalization", "Network", "Bluetooth", "Sound", "Display", "Battery & Power",
                                            "Storage", "Notifications", "Date and Time", "Keyboard & Mouse", "Accounts", "Applications" };
typedef struct { ui_rect_t r; int id; } hit_t;
enum { A_SB = 100, A_MOUSE_M = 1, A_MOUSE_P, A_WPREV, A_WNEXT, A_WFIT, A_SLEEP, A_REBOOT, A_OFF, A_FMT, A_TZM, A_TZP, A_FILES, A_NCLEAR, A_KBD = 91, A_RD_MORE = 90, A_RD_MOUNT = 300, A_RD_OPEN = 320, A_MODE = 400, A_TMODE = 500, A_THUE = 520, A_TAUTO = 540, A_TCB = 560, A_APPR = 580 };
static hit_t hits[48]; static int nh, page, hover_id, confirm, mx_, my_, rd_off; static const char *rd_msg;

static ui_rect_t R(int x, int y, int w, int h) { ui_rect_t r = { x, y, w, h }; return r; }
static void btn(ui_rect_t r, const char *label, int style, int id, int enabled) {
    if (nh < 48) { hits[nh].r = r; hits[nh].id = enabled ? id : 0; nh++; }
    ui_button(r, label, style, ui_in(r, mx_, my_), enabled);
}
static void kv(int y, const char *k, const char *v, unsigned vcol) {
    draw_text(CX + 14, y, k, T_MUTED, FACE_BODY);
    char t[64]; ui_ellipsize(t, sizeof t, v, CW - 28 - text_width(k, FACE_BODY) - 16, FACE_BOLD);
    draw_text(CX + CW - 14 - text_width(t, FACE_BOLD), y, t, vcol, FACE_BOLD);
}
static void note(int y, const char *s) { draw_text(CX + 2, y, s, T_FAINT, FACE_BODY); }
static unsigned scol(int st) { return st == 0 ? T_SUCCESS : st == 1 ? T_WARNING : T_MUTED; }
static void title(const char *t, const char *sub) { draw_text(CX, 16, t, T_TEXT, FACE_LARGE); if (sub) draw_text(CX, 46, sub, T_MUTED, FACE_BODY); }
static void swatch(int x, int y, unsigned c, const char *n) { fill_round(x, y, 40, 26, 8, c); draw_text(x + 48, y + 4, n, T_MUTED, FACE_BODY); }

static void svc_page(const char *t, const char *sub, int kind, const char *label_ok, const char *label_dev, const char *label_none) {
    ui_svc_t s; sys_svc(kind, 0, &s);
    title(t, sub);
    ui_card(R(CX, 76, CW, 100));
    kv(88, "Status", s.state == 0 ? label_ok : s.devices ? "Driver missing" : s.state == 3 ? "Not supported" : label_none, scol(s.state == 0 ? 0 : s.devices ? 1 : 2));
    kv(114, label_dev, s.devices ? s.name : "none found", T_TEXT);
    kv(140, "Devices found", s.devices ? "1 or more" : "0", T_TEXT);
    note(190, s.reason);
}
static void page_system(void) {
    title("System Information", "Live values from the kernel");
    char t[64]; int cpu = hw_control(HW_CPU_USAGE, 0), tot = hw_control(HW_MEM_TOTAL_KIB, 0), fr = hw_control(HW_MEM_FREE_KIB, 0);
    int up = hw_control(HW_UPTIME_MS, 0) / 1000, np = hw_control(HW_NPROCS, 0);
    int used = tot > 0 ? tot - fr : 0, mp = tot > 0 ? (int)((unsigned)(used / 16) * 100u / (unsigned)(tot / 16)) : 0;
    ui_card(R(CX, 76, CW, 150));
    snprintf(t, sizeof t, "CPU  %d%%", cpu < 0 ? 0 : cpu); draw_text(CX + 14, 88, t, T_MUTED, FACE_BODY); ui_gauge(CX + 110, 94, CW - 130, cpu, cpu > 80 ? T_ERROR : T_SUCCESS);
    snprintf(t, sizeof t, "Memory  %d / %d MiB", used / 1024, tot / 1024); draw_text(CX + 14, 118, t, T_MUTED, FACE_BODY); ui_gauge(CX + 210, 124, CW - 230, mp, mp > 80 ? T_WARNING : UI_ACC);
    snprintf(t, sizeof t, "%d:%02d:%02d", up / 3600, up / 60 % 60, up % 60); kv(150, "Uptime", t, T_TEXT);
    snprintf(t, sizeof t, "%d", np); kv(176, "Processes", t, T_TEXT);
    snprintf(t, sizeof t, "%d x %d", hw_control(HW_DISPLAY_W, 0), hw_control(HW_DISPLAY_H, 0)); kv(200, "Display", t, T_TEXT);
    ui_card(R(CX, 238, CW, 56)); kv(250, "SaarOS", "version 0.15.3 (64-bit)", T_TEXT); kv(272, "Kernel", "x86_64, apps run in ring 3", T_TEXT);
}
static void page_appearance(void) {
    title("Appearance", "Colours are grouped by meaning");
    int ap = hw_control(HW_THEME, 16u << 16);                                   /* appearance: 0 Dark, 1 Light, 2 Glass (saved in theme.cfg, restored at boot) */
    ui_card(R(CX, 76, CW, 80));
    draw_text(CX + 14, 86, "Mode", T_TEXT, FACE_BOLD);
    const char *an = ap == 2 ? "Glass" : ap == 1 ? "Light" : "Dark";
    draw_text(CX + CW - 14 - text_width(an, FACE_BODY), 86, an, T_MUTED, FACE_BODY);
    { int bw = (CW - 28 - 16) / 3;
      btn(R(CX + 14, 112, bw, 32), "Dark", ap == 0 ? UI_BTN_PRIMARY : UI_BTN, A_APPR, 1);
      btn(R(CX + 14 + bw + 8, 112, bw, 32), "Light", ap == 1 ? UI_BTN_PRIMARY : UI_BTN, A_APPR + 1, 1);
      btn(R(CX + 14 + 2 * (bw + 8), 112, bw, 32), "Glass", ap == 2 ? UI_BTN_PRIMARY : UI_BTN, A_APPR + 2, 1); }
    note(164, "Applies desktop-wide. Saved if the disk is writable.");
    ui_card(R(CX, 190, CW, 160));
    draw_text(CX + 14, 200, "Brand (follows the wallpaper)", T_TEXT, FACE_BOLD);
    swatch(CX + 14, 224, UI_ACC, "Accent"); swatch(CX + 154, 224, UI_ACC2, "Light"); swatch(CX + 294, 224, UI_ON, "On accent");
    draw_text(CX + 14, 258, "Semantic (fixed meaning)", T_TEXT, FACE_BOLD);
    swatch(CX + 14, 282, T_SUCCESS, "OK"); swatch(CX + 104, 282, T_WARNING, "Warn"); swatch(CX + 204, 282, T_ERROR, "Error"); swatch(CX + 304, 282, T_INFO, "Info");
    draw_text(CX + 14, 314, "Neutral", T_TEXT, FACE_BOLD);
    fill_round(CX + 100, 316, 28, 18, 6, T_SURFACE); fill_round(CX + 134, 316, 28, 18, 6, T_SURFACE2); fill_round(CX + 168, 316, 28, 18, 6, T_TILE); fill_round(CX + 202, 316, 28, 18, 6, T_TEXT);
}
static const signed char WHEEL[36][2] = {{30,0},{30,-5},{28,-10},{26,-15},{23,-19},{19,-23},{15,-26},{10,-28},{5,-30},{0,-30},{-5,-30},{-10,-28},{-15,-26},{-19,-23},{-23,-19},{-26,-15},{-28,-10},{-30,-5},{-30,0},{-30,5},{-28,10},{-26,15},{-23,19},{-19,23},{-15,26},{-10,28},{-5,30},{0,30},{5,30},{10,28},{15,26},{19,23},{23,19},{26,15},{28,10},{30,5}};
static void theme_card(int y) {                       /* colour scheme: harmony mode, manual hue override, live palette + colour wheel */
    ui_card(R(CX, y, CW, 170));
    int mode = hw_control(HW_THEME, 0), hue = hw_control(HW_THEME, 2 << 16);
    char t[40]; draw_text(CX + 14, y + 10, "Colour scheme", T_TEXT, FACE_BOLD);
    if (hue < 0) snprintf(t, sizeof t, "Auto: follows wallpaper"); else snprintf(t, sizeof t, "Manual hue %d", hue);
    draw_text(CX + CW - 14 - text_width(t, FACE_BODY), y + 10, t, T_MUTED, FACE_BODY);
    static const char *const mn[] = { "Complementary", "Analogous", "Triadic" };
    int bw = (CW - 28 - 16) / 3;
    for (int i = 0; i < 3; i++) btn(R(CX + 14 + i * (bw + 8), y + 34, bw, 28), mn[i], i == mode ? UI_BTN_PRIMARY : UI_BTN, A_TMODE + i, 1);
    draw_text(CX + 14, y + 74, "Hue", T_MUTED, FACE_BODY);
    for (int i = 0; i < 12; i++) {
        ui_rect_t r = R(CX + 52 + i * 25, y + 70, 21, 22); unsigned c = (unsigned)hw_control(HW_THEME, (8u << 16) | (unsigned)(i * 30)) & 0xFFFFFFu;
        int on = hue >= 0 && (hue + 15) / 30 % 12 == i;
        if (on) fill_round(r.x - 2, r.y - 2, r.w + 4, r.h + 4, 8, T_TEXT);
        fill_round(r.x, r.y, r.w, r.h, 6, c); if (nh < 48) { hits[nh].r = r; hits[nh].id = A_THUE + i; nh++; }
    }
    btn(R(CX + CW - 14 - 56, y + 68, 56, 26), "Auto", hue < 0 ? UI_BTN_PRIMARY : UI_BTN, A_TAUTO, 1);
    unsigned pal[3] = { UI_ACC, UI_COMP, UI_COMP2 }; static const char *const pn[] = { "Accent", "Partner", "Partner 2" };
    for (int i = 0; i < 3; i++) { fill_round(CX + 14, y + 104 + i * 22, 36, 18, 6, pal[i]); draw_text(CX + 58, y + 104 + i * 22 + 1, pn[i], T_MUTED, FACE_BODY); }
    { int cb = hw_control(HW_THEME, 12u << 16), tw = CW - 150 - 96; if (tw > 190) tw = 190;
      btn(R(CX + 150, y + 124, tw, 28), cb ? "Colour-blind safe: On" : "Colour-blind safe: Off", cb ? UI_BTN_PRIMARY : UI_BTN, A_TCB, 1); }
    int wx = CX + CW - 56, wy = y + 128;                                          /* wheel: every 10 degrees, rings mark accent and partners */
    for (int i = 0; i < 36; i++) fill_round(wx + WHEEL[i][0] - 3, wy + WHEEL[i][1] - 3, 7, 7, 3, (unsigned)hw_control(HW_THEME, (8u << 16) | (unsigned)(i * 10)) & 0xFFFFFFu);
    for (int k = 0; k < 3; k++) { int h = hw_control(HW_THEME, (unsigned)(9 + k) << 16) / 10 % 36; if (h < 0) h = 0;
        fill_round(wx + WHEEL[h][0] * 2 / 3 - 4, wy + WHEEL[h][1] * 2 / 3 - 4, 9, 9, 4, T_TEXT); fill_round(wx + WHEEL[h][0] * 2 / 3 - 3, wy + WHEEL[h][1] * 2 / 3 - 3, 7, 7, 3, pal[k]); }
}
static void page_personal(void) {
    title("Personalization", "Wallpaper sets the colours; pick a scheme");
    ui_card(R(CX, 76, CW, 70));
    draw_text(CX + 14, 86, "Wallpaper", T_TEXT, FACE_BOLD);
    btn(R(CX + 14, 108, 36, 30), "<", UI_BTN, A_WPREV, 1); btn(R(CX + CW - 50, 108, 36, 30), ">", UI_BTN, A_WNEXT, 1);
    char nm[32], sh[40]; if (wall_name(wall_current(), nm) < 0) nm[0] = 0;
    ui_ellipsize(sh, sizeof sh, nm, CW - 130, FACE_BODY);
    draw_text(CX + (CW - text_width(sh, FACE_BODY)) / 2, 114, sh, T_TEXT, FACE_BODY);
    char t[32]; snprintf(t, sizeof t, "%d of %d", wall_current() + 1, wall_count());
    note(156, t);
    ui_card(R(CX, 180, CW, 50));
    draw_text(CX + 14, 196, "Picture fit", T_TEXT, FACE_BOLD);
    static const char *const fit[] = { "Fill", "Fit", "Stretch" };
    int fm = wall_mode(); if (fm < 0 || fm > 2) fm = 0;
    btn(R(CX + CW - 114, 190, 100, 30), fit[fm], UI_BTN, A_WFIT, 1);
    theme_card(238);
}
static const char *mode_msg;
static int d_w, d_h;
static void page_display(void) {
    ui_display_t d; title("Display", "What the kernel reports for the screen");
    ui_card(R(CX, 76, CW, 150));
    if (sys_svc(7, 0, &d) == 0) {
        d_w = d.w; d_h = d.h;
        char t[48]; snprintf(t, sizeof t, "%d x %d, %d-bit", d.w, d.h, d.bpp); kv(88, "Resolution", t, T_TEXT);
        kv(114, "Adapter", d.adapter, T_TEXT);
        kv(140, "Refresh rate", d.refresh ? "known" : "not reported", T_MUTED);
        snprintf(t, sizeof t, "%d%% (fixed)", d.scale_pct); kv(166, "Scaling", t, T_TEXT);
        kv(192, "Brightness", d.brightness ? "adjustable" : "not supported", T_MUTED);
    }
    int nm = hw_control(HW_DISPLAY_MODE_COUNT, 0);               /* only where the adapter can really switch (QEMU, VirtualBox); never on UEFI/GOP */
    if (nm > 0) {
        if (nm > 8) nm = 8;
        draw_text(CX + 2, 238, "Resolution", T_TEXT, FACE_BOLD);
        for (int i = 0; i < nm; i++) {
            int m = hw_control(HW_DISPLAY_MODE_AT, i); if (m < 0) continue;
            char t[16]; snprintf(t, sizeof t, "%d x %d", m >> 16, m & 0xFFFF);
            int cur = d_w == (m >> 16) && d_h == (m & 0xFFFF);
            btn(R(CX + (i % 4) * 110, 258 + (i / 4) * 36, 104, 30), t, cur ? UI_BTN_PRIMARY : UI_BTN, A_MODE + i, 1);
        }
        note(334, mode_msg ? mode_msg : "Windows are moved back on screen. Brightness and scaling need a display driver.");
    } else {
        note(238, "Changing resolution, scaling or brightness needs a display driver.");
        note(258, "No such controls are shown until the system can apply them.");
    }
}
static void page_power(void) {
    ui_svc_t b; sys_svc(6, 0, &b); title("Battery and Power", "Restart or shut down the machine");
    ui_card(R(CX, 76, CW, 36)); kv(86, "Battery", b.devices >= 0 ? "present" : "unknown", T_WARNING); note(120, b.reason);
    draw_text(CX + 2, 176, confirm ? "Click again to confirm. Running programs will end." : "Restart and shut down end every running program.", confirm ? T_WARNING : T_MUTED, FACE_BODY);
    btn(R(CX, 206, 110, 40), "Sleep", UI_BTN, A_SLEEP, 1);
    btn(R(CX + 118, 206, 130, 40), confirm == 1 ? "Confirm" : "Restart", confirm == 1 ? UI_BTN_DANGER : UI_BTN, A_REBOOT, 1);
    btn(R(CX + 256, 206, 140, 40), confirm == 2 ? "Confirm" : "Shut down", UI_BTN_DANGER, A_OFF, 1);
    note(256, "Sleep halts the CPU until the next interrupt (move the mouse).");
}
static void page_storage(void) {
    title("Storage", "Drives and how full they are");
    for (int i = 0; i < 2; i++) {
        ui_storage_t s; sys_svc(11, i, &s); int y = 76 + i * 96;
        ui_card(R(CX, y, CW, 86)); draw_text(CX + 14, y + 10, s.name, T_TEXT, FACE_BOLD);
        draw_text(CX + CW - 14 - text_width(s.kind, FACE_BODY), y + 10, s.kind, T_FAINT, FACE_BODY);
        if (!s.present) draw_text(CX + 14, y + 36, "Not present", T_WARNING, FACE_BODY);
        else if (!s.mounted) draw_text(CX + 14, y + 36, "Not formatted", T_WARNING, FACE_BODY);
        else {
            char a[24], c[24], t[56]; ui_kib(a, s.used_kib); ui_kib(c, s.total_kib); snprintf(t, sizeof t, "%s used of %s", a, c);
            ui_gauge(CX + 14, y + 38, CW - 28, s.total_kib ? (int)((unsigned long)s.used_kib * 100 / s.total_kib) : 0, UI_ACC);
            draw_text(CX + 14, y + 56, t, T_MUTED, FACE_BODY);
            if (s.is_volatile) draw_text(CX + CW - 14 - text_width("Cleared on restart", FACE_BODY), y + 56, "Cleared on restart", T_WARNING, FACE_BODY);
        }
    }
    int tb = sys_trash(7, 0, 0);
    char t[48], z[24]; ui_size(z, (unsigned long)(tb > 0 ? tb : 0)); snprintf(t, sizeof t, "%d item%s, %s", sys_trash(0, 0, 0), sys_trash(0, 0, 0) == 1 ? "" : "s", z); kv(276, "Trash", t, T_TEXT);
    int nrd = hw_control(HW_RODISK_COUNT, 0); if (nrd < 0) nrd = 0; if (nrd > 16) nrd = 16;
    if (nrd <= 0) { btn(R(CX, 308, 130, 36), "Open Files", UI_BTN_PRIMARY, A_FILES, 1); return; }
    btn(R(CX, 296, 130, 32), "Open Files", UI_BTN_PRIMARY, A_FILES, 1);
    draw_text(CX + 2, 334, "Other disks (read-only, never written)", T_MUTED, FACE_BOLD);
    if (nrd > 2) { char m[24]; snprintf(m, sizeof m, "More (%d)", nrd - 2); btn(R(CX + CW - 90, 330, 90, 22), m, UI_BTN, A_RD_MORE, 1); }
    if (rd_off >= nrd) rd_off = 0;
    for (int k = 0; k < 2 && rd_off + k < nrd; k++) {
        int i = rd_off + k, y = 354 + k * 30; ui_rodisk_t d; if (sys_svc(13, i, &d) < 0) continue;
        char l[64], e[64]; snprintf(l, sizeof l, "%s  %s  %s  %uM", d.dev, d.label[0] ? d.label : "-", d.fstype, d.size_mib);
        ui_ellipsize(e, sizeof e, l, CW - 190, FACE_BODY); draw_text(CX + 4, y + 6, e, d.mounted ? T_TEXT : T_MUTED, FACE_BODY);
        btn(R(CX + CW - 176, y, 90, 26), d.mounted ? "Unmount" : "Mount", UI_BTN, A_RD_MOUNT + i, 1);
        btn(R(CX + CW - 80, y, 80, 26), "Open", UI_BTN_PRIMARY, A_RD_OPEN + i, d.mounted);
    }
    if (rd_msg) draw_text(CX + 150, 298, rd_msg, T_WARNING, FACE_BODY);
}
static void page_notif(void) {
    int n = sys_notify(1, 0, 0); title("Notifications", "History kept by the notification service");
    char t[40]; snprintf(t, sizeof t, "%d in history", n); ui_card(R(CX, 76, CW, 36)); kv(86, "Stored", t, T_TEXT);
    int y = 124;
    for (int i = 0; i < n && i < 5; i++) {
        ui_notif_t nn; if (sys_notify(2, i, &nn) < 0) break;
        char a[48]; ui_ellipsize(a, sizeof a, nn.title, CW - 120, FACE_BODY);
        draw_text(CX + 4, y, a, T_TEXT, FACE_BODY);
        char s[24]; snprintf(s, sizeof s, "%s", nn.app); if (s[0] >= 'a' && s[0] <= 'z') s[0] = (char)(s[0] - 32);
        draw_text(CX + CW - text_width(s, FACE_BODY), y, s, T_FAINT, FACE_BODY); y += 24;
    }
    if (!n) note(124, "Nothing yet. Apps post here through the notification service.");
    btn(R(CX, 270, 120, 36), "Clear all", UI_BTN, A_NCLEAR, n > 0);
}
static void page_time(void) {
    ui_clock_t c; sys_svc(8, 0, &c); title("Date and Time", "Read from the hardware clock");
    char t[48]; ui_card(R(CX, 76, CW, 110));
    if (c.y) {
        snprintf(t, sizeof t, "%04d-%02d-%02d", c.y, c.mo, c.d); kv(88, "Date", t, T_TEXT);
        if (c.fmt24) snprintf(t, sizeof t, "%02d:%02d:%02d", c.h, c.m, c.s); else snprintf(t, sizeof t, "%d:%02d:%02d %s", c.h % 12 ? c.h % 12 : 12, c.m, c.s, c.h < 12 ? "AM" : "PM");
        kv(114, "Time", t, T_TEXT);
    } else kv(88, "Clock", "unavailable", T_WARNING);
    kv(140, "Time format", c.fmt24 ? "24-hour" : "12-hour", T_TEXT);
    int a = c.tz_min < 0 ? -c.tz_min : c.tz_min;
    snprintf(t, sizeof t, "UTC%c%d:%02d", c.tz_min < 0 ? '-' : '+', a / 60, a % 60); kv(164, "Offset from clock", t, T_TEXT);
    btn(R(CX, 200, 140, 34), "Switch 12/24 h", UI_BTN, A_FMT, 1); btn(R(CX + 150, 200, 40, 34), "-", UI_BTN, A_TZM, 1); btn(R(CX + 196, 200, 40, 34), "+", UI_BTN, A_TZP, 1);
    note(246, "The offset is added to the hardware clock (30-minute steps).");
    if (!c.persisted) note(266, "Not saved: no formatted disk.");
}
static void page_input(void) {
    int sens = hw_control(HW_MOUSE_SENS_GET, 0); char t[24]; title("Keyboard and Mouse", NULL);
    ui_card(R(CX, 76, CW, 56)); draw_text(CX + 14, 92, "Mouse speed", T_TEXT, FACE_BOLD);
    btn(R(CX + CW - 150, 84, 36, 32), "-", UI_BTN, A_MOUSE_M, 1); btn(R(CX + CW - 50, 84, 36, 32), "+", UI_BTN, A_MOUSE_P, 1);
    snprintf(t, sizeof t, "%d%%", sens); draw_text(CX + CW - 114 + (64 - text_width(t, FACE_BODY)) / 2, 92, t, T_TEXT, FACE_BODY);
    static const char *const kn[4] = { "US", "UK", "Dvorak", "Colemak" }; int kl = hw_control(HW_KBD_LAYOUT_GET, 0); if (kl < 0 || kl > 3) kl = 0;
    ui_card(R(CX, 144, CW, 44)); draw_text(CX + 14, 158, "Keyboard layout", T_TEXT, FACE_BOLD);
    btn(R(CX + CW - 150, 150, 136, 32), kn[kl], UI_BTN, A_KBD, 1);
    note(198, "Alt+Space launcher, Alt+Q Quick Settings,"); note(216, "Alt+N notifications, Alt+F Files.");
}
static void page_accounts(void) { title("Accounts", NULL); ui_state(R(CX, 90, CW, 240), "Single-user system", "No accounts or sign-in exist yet.", T_MUTED); }
static void page_apps(void) {
    title("Applications", "Built into this SaarOS image");
    static const char *const app[4] = { "Files", "Notepad", "Calculator", "Settings" };
    static const char *const what[4] = { "File manager and Trash", "Text editor", "Integer calculator", "System configuration" };
    ui_card(R(CX, 76, CW, 4 * 28 + 16));
    for (int i = 0; i < 4; i++) { draw_text(CX + 14, 88 + i * 28, app[i], T_TEXT, FACE_BOLD); draw_text(CX + CW - 14 - text_width(what[i], FACE_BODY), 88 + i * 28, what[i], T_MUTED, FACE_BODY); }
    note(212, "Packages (.sapp) are managed from the shell: pkginstall, pkglist, pkgrm.");
}

static void draw(void) {
    fill_rect(0, 0, W, H, T_SURFACE); nh = 0;
    fill_rect(0, 0, SB_W, H, T_PAPER); fill_rect(SB_W, 0, 1, H, T_BORDER);
    for (int i = 0; i < P_COUNT; i++) {
        ui_rect_t r = R(8, 10 + i * 28, SB_W - 16, 26);
        if (nh < 48) { hits[nh].r = r; hits[nh].id = A_SB + i; nh++; }
        ui_sidebar_item_icon(r, names[i], page == i, hover_id == A_SB + i, settings_icons[i]);
    }
    switch (page) {
    case P_SYSTEM: page_system(); break;
    case P_APPEARANCE: page_appearance(); break;
    case P_PERSONAL: page_personal(); break;
    case P_NETWORK: {
        ui_svc_t e; sys_svc(1, 0, &e);
        svc_page("Network", "Wi-Fi and wired adapters", 2, "Ready", "Wi-Fi adapter", "No adapter");
        ui_card(R(CX, 236, CW, 60)); kv(246, "Wired adapter", e.devices ? e.name : "none found", T_TEXT); kv(270, "Connection", "No network stack", T_MUTED);
        ui_card(R(CX, 306, CW, 62)); kv(316, "Quick Share", "Unavailable", T_WARNING); note(342, "Needs working Wi-Fi + Bluetooth drivers and a transfer service."); break;
    }
    case P_BT: svc_page("Bluetooth", "Nearby and paired devices", 3, "Ready", "Controller", "No controller"); break;
    case P_SOUND: svc_page("Sound", "Output and input devices", 4, "Ready", "Audio device", "No device"); break;
    case P_DISPLAY: page_display(); break;
    case P_POWER: page_power(); break;
    case P_STORAGE: page_storage(); break;
    case P_NOTIF: page_notif(); break;
    case P_TIME: page_time(); break;
    case P_INPUT: page_input(); break;
    case P_ACCOUNTS: page_accounts(); break;
    case P_APPS: page_apps(); break;
    }
}
static int hit(int x, int y) { for (int i = nh - 1; i >= 0; i--) if (ui_in(hits[i].r, x, y)) return hits[i].id; return 0; }
static void act(int id) {
    int sens = hw_control(HW_MOUSE_SENS_GET, 0); ui_clock_t c;
    if (id >= A_MODE && id < A_TMODE) { int m = hw_control(HW_DISPLAY_MODE_AT, id - A_MODE); mode_msg = (m >= 0 && hw_control(HW_DISPLAY_MODE_SET, (uint32_t)m) == 0) ? NULL : "That size was refused by the display adapter."; return; }
    if (id == A_KBD) { int kl = hw_control(HW_KBD_LAYOUT_GET, 0); hw_control(HW_KBD_LAYOUT_SET, (kl + 1) % 4); return; }
    if (id == A_RD_MORE) { rd_off += 2; return; }
    if (id >= A_RD_OPEN && id < A_MODE) { char a[32]; ui_rodisk_t d; if (sys_svc(13, id - A_RD_OPEN, &d) >= 0 && d.mounted) { snprintf(a, sizeof a, "ro/%s", d.dev); sys_launch("files", a); } return; }
    if (id >= A_RD_MOUNT && id < A_RD_OPEN) {
        int i = id - A_RD_MOUNT; ui_rodisk_t d; if (sys_svc(13, i, &d) < 0) return;
        int r = d.mounted ? hw_control(HW_RODISK_UNMOUNT, i) : hw_control(HW_RODISK_MOUNT, i | 0x10000);
        rd_msg = r < 0 ? (d.mounted ? "Unmount failed" : "Mount failed (unsupported or busy)") : NULL; return;
    }
    if (id >= A_TMODE && id < A_TMODE + 3) { hw_control(HW_THEME, (1u << 16) | (unsigned)(id - A_TMODE)); return; }
    if (id >= A_THUE && id < A_THUE + 12) { hw_control(HW_THEME, (3u << 16) | (unsigned)((id - A_THUE) * 30)); return; }
    if (id >= A_APPR && id <= A_APPR + 2) { hw_control(HW_THEME, (17u << 16) | (unsigned)(id - A_APPR)); return; }
    if (id == A_TCB) { hw_control(HW_THEME, (13u << 16) | (unsigned)!hw_control(HW_THEME, 12u << 16)); return; }
    if (id == A_TAUTO) { hw_control(HW_THEME, (3u << 16) | 0xFFFFu); return; }
    if (id >= A_SB) { page = id - A_SB; confirm = 0; rd_msg = NULL; return; }
    switch (id) {
    case A_MOUSE_M: hw_control(HW_MOUSE_SENS_SET, sens - 25 < 25 ? 25 : sens - 25); break;
    case A_MOUSE_P: hw_control(HW_MOUSE_SENS_SET, sens + 25 > 300 ? 300 : sens + 25); break;
    case A_WPREV: case A_WNEXT: { int n = wall_count(), cur = wall_current(); if (n > 1) wall_set(id == A_WPREV ? (cur + n - 1) % n : (cur + 1) % n); break; }
    case A_WFIT: wall_set_mode((wall_mode() + 1) % 3); break;
    case A_SLEEP: hw_control(HW_CPU_SLEEP, 0); break;
    case A_REBOOT: if (confirm == 1) hw_control(HW_REBOOT, 0); confirm = 1; return;
    case A_OFF: if (confirm == 2) hw_control(HW_SHUTDOWN, 0); confirm = 2; return;
    case A_FMT: sys_svc(8, 0, &c); sys_svc(9, !c.fmt24, 0); break;
    case A_TZM: sys_svc(8, 0, &c); sys_svc(10, c.tz_min - 30, 0); break;
    case A_TZP: sys_svc(8, 0, &c); sys_svc(10, c.tz_min + 30, 0); break;
    case A_FILES: sys_launch("files", ""); break;
    case A_NCLEAR: sys_notify(4, 0, 0); break;
    }
    confirm = 0;
}

int main(void) {
    if (win_create(W, H, "Settings") < 0) return 1;
    char arg[32]; sys_arg(arg);
    static const char *const key[] = { "system", "appearance", "personalization", "network", "bluetooth", "sound", "display", "power", "storage", "notifications", "time", "input", "accounts", "apps" };
    for (int i = 0; i < P_COUNT; i++) if (!strcmp(arg, key[i])) page = i;
    unsigned last = ticks();
    draw();
    for (;;) {
        event_t e; int t = get_event(&e, 0);
        if (t == EV_CLOSE) return 0;
        if (t == EV_MOUSE_MOVE) { mx_ = e.a; my_ = e.b; hover_id = hit(e.a, e.b); }
        else if (t == EV_MOUSE_DOWN) { mx_ = e.a; my_ = e.b; int id = hit(e.a, e.b); if (id) act(id); draw(); last = ticks(); }
        else if (t == EV_KEY) { if (e.a == KEY_DOWN) page = (page + 1) % P_COUNT; else if (e.a == KEY_UP) page = (page + P_COUNT - 1) % P_COUNT; confirm = 0; }
        if (t == EV_MOUSE_MOVE || t == EV_KEY || ticks() - last >= 50) { draw(); last = ticks(); }
    }
}
