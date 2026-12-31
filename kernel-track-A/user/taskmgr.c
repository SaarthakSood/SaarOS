/* SaarOS Task Manager (UI only). All process logic (sort, filter, CPU%, kill policy) lives in the Rust crate saar_tm behind SVC 16
 * (src/tm_bridge.c); this file only draws and routes input. Colours come exclusively from the theme tokens (T_* / UI_*), so Dark and Light
 * (Settings > Appearance) both work; geometry is computed from the window size by layout(), so every size from 600x420 up to the
 * 900x560 desktop cap is laid out without clipping.
 * TRUTH RULES: per-process Disk/Network show "-" (the kernel keeps no per-process I/O counters). The Disk card is system READ
 * throughput (HW_DISK_READ_KIB) and the Network card is e1000 rx+tx (HW_NET_BYTES_KIB). Nothing is invented. */
#include "ui.h"
#define RH 28                    /* table row height */
#define HN 60                    /* history samples (1 per second) */
#define MAXROWS 16
#define NSIDE 9

typedef struct { unsigned procs, running, runnable, blocked, sleeping, zombies, total_cpu_x10, pad; unsigned long long total_mem_kib; } tm_sum_t;
typedef struct { int pid, ppid; unsigned cpu_x10, mem_kib; int state; unsigned char native, thread; unsigned short nthr; char name[32]; char state_str[12]; } tm_row_t;
enum { OP_REFRESH, OP_SORT, OP_FILTER, OP_SUM, OP_ROW, OP_KILL };
enum { G_CPU, G_MEM, G_DISK, G_NET, G_GRID, G_PULSE, G_CLOCK, G_ROCKET, G_USER, G_LIST, G_GEAR, G_INFO, G_SEARCH };
enum { D_NONE, D_END, D_RUN, D_PROPS };
enum { P_PROC, P_PERF, P_HIST, P_STARTUP, P_USERS, P_DETAILS, P_SERVICES, P_SETTINGS, P_ABOUT };

static const char *const COLS[7] = { "Name", "Status", "CPU", "Memory", "Disk", "Network", "PID" };
static const int COLW[7] = { 0, 98, 64, 92, 84, 84, 56 };          /* fixed column widths; Name takes the rest */
static const int KEYOF[7] = { 1, 4, 2, 3, -1, -1, 0 };             /* column -> saar_tm sort key (-1 = not sortable) */
static const char *const SIDE[NSIDE] = { "Processes", "Performance", "App History", "Startup Apps", "Users", "Details", "Services", "Settings", "About SaarOS" };
static const int SIDEG[NSIDE] = { G_GRID, G_PULSE, G_CLOCK, G_ROCKET, G_USER, G_LIST, G_GEAR, G_GEAR, G_INFO };

/* ---- geometry (layout()) ---- */
static int WW = 900, WH = 560, SBW, CX, CW, compact, brand, card_cols, card_h, cards_h, head_y, TY, ROWS, DY, show_detail;
static int colx[7], colvis[7];
/* ---- state ---- */
static int count, sel_pid = -1, scroll, sort_col = 6, sort_desc, dialog, dirty = 1, page, has_sel, hmx = -1, hmy = -1, hover_key = -1;
static char filter[32], status[48] = "Ready", sel_name[32], runbuf[16];
static tm_sum_t sum;
static tm_row_t rows[MAXROWS], sel_row;
static unsigned cpu_pct, mem_pct, mem_used_kib, mem_total_kib, disk_kibs, net_kbps;
static unsigned h_cpu[HN], h_mem[HN], h_disk[HN], h_net[HN], h_scpu[HN], h_smem[HN];
static unsigned last_disk, last_net, last_samp;
static int samp_init;
static ui_dialog_t dlg;

static int svc(int op, int v, void *buf) { return sys_svc(16, op | (v << 8), buf); }
static ui_rect_t R(int x, int y, int w, int h) { ui_rect_t r = { x, y, w, h }; return r; }
static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static void layout(void) {
    compact = WW < 780; SBW = compact ? 64 : WW >= 860 ? 188 : 172;
    CX = SBW + 16; CW = WW - CX - 16; brand = WH >= 480;
    card_cols = CW >= 560 ? 4 : 2; card_h = card_cols == 4 ? (WH >= 520 ? 110 : 96) : 72; cards_h = card_cols == 4 ? card_h : 2 * card_h + 10;
    head_y = 52 + cards_h + 12; TY = head_y + 34 + 10; show_detail = WH >= 500;
    ROWS = clampi((WH - 28 - 10 - TY - 38 - (show_detail ? 66 : 0)) / RH, 1, MAXROWS);
    DY = TY + 30 + ROWS * RH + 8 + 10;
    int cum = 0, i; for (i = 0; i < 7; i++) colvis[i] = 1;
    if (CW < 660) colvis[4] = colvis[5] = 0;                         /* narrow: drop the two columns that only ever show "-" */
    for (i = 6; i >= 1; i--) if (colvis[i]) { cum += COLW[i]; colx[i] = CW - 22 - cum; }
    colx[0] = 14;
}
static ui_rect_t search_r(void) { return R(CX, 12, CW, 34); }
static ui_rect_t end_r(void) { return R(CX + CW - 124 - 8 - 132, head_y, 124, 34); }
static ui_rect_t run_r(void) { return R(CX + CW - 132, head_y, 132, 34); }
static ui_rect_t side_r(int i) {
    int h = 36, gap = 4, x = compact ? 10 : 12, w = SBW - 2 * x;
    if (i < 7) return R(x, (brand ? 62 : 14) + i * (h + gap), w, h);
    return R(x, WH - 28 - 10 - 2 * h - gap + (i - 7) * (h + gap), w, h);
}
static int next_vis(int c) { for (int i = c + 1; i < 7; i++) if (colvis[i]) return i; return -1; }
static ui_rect_t hdr_r(int c) { int n = next_vis(c), x = CX + colx[c] - 6; return R(x, TY, (n < 0 ? CX + CW : CX + colx[n] - 6) - x, 28); }
static ui_rect_t row_r(int i) { return R(CX + 6, TY + 30 + i * RH, CW - 12, RH); }
static ui_rect_t props_r(void) { return R(CX + CW - 140 - 12, DY + 29, 140, 24); }
static ui_rect_t files_r(void) { return R(CX + CW - 140 - 12, DY + 3, 140, 24); }
static int hot(ui_rect_t r) { return hmx >= 0 && ui_in(r, hmx, hmy); }

static void push(unsigned *a, unsigned v) { for (int i = 0; i < HN - 1; i++) a[i] = a[i + 1]; a[HN - 1] = v; }
static unsigned vmax(const unsigned *a, int n) { unsigned m = 1; for (int i = 0; i < n; i++) if (a[i] > m) m = a[i]; return m; }
static void fmt_mem(char *b, unsigned kib) {
    if (kib >= 1048576u) { unsigned t = (unsigned)((unsigned long long)kib * 10 / 1048576u); snprintf(b, 24, "%u.%u GB", t / 10, t % 10); }
    else { unsigned t = kib * 10 / 1024; snprintf(b, 24, "%u.%u MB", t / 10, t % 10); }
}
static void fmt_disk(char *b, unsigned kibs) {
    if (kibs >= 1024) { unsigned t = kibs * 10 / 1024; snprintf(b, 24, "%u.%u MB/s", t / 10, t % 10); } else snprintf(b, 24, "%u KB/s", kibs);
}
static void fmt_net(char *b, unsigned kbps) {
    if (kbps >= 1000) { unsigned t = kbps / 100; snprintf(b, 24, "%u.%u Mbps", t / 10, t % 10); } else snprintf(b, 24, "%u Kbps", kbps);
}

/* once per second: system counters + sparkline history */
static void sample(void) {
    unsigned now = ticks(), d = (unsigned)hw_control(HW_DISK_READ_KIB, 0), n = (unsigned)hw_control(HW_NET_BYTES_KIB, 0);
    unsigned dt = now - last_samp; if (dt < 10) dt = 10;
    cpu_pct = (unsigned)hw_control(HW_CPU_USAGE, 0); if (cpu_pct > 100) cpu_pct = 100;
    mem_total_kib = (unsigned)hw_control(HW_MEM_TOTAL_KIB, 0);
    unsigned fr = (unsigned)hw_control(HW_MEM_FREE_KIB, 0);
    mem_used_kib = mem_total_kib > fr ? mem_total_kib - fr : 0;
    mem_pct = mem_total_kib ? (unsigned)((unsigned long long)mem_used_kib * 100 / mem_total_kib) : 0;
    if (!samp_init) { samp_init = 1; last_disk = d; last_net = n; last_samp = now; return; }
    disk_kibs = (unsigned)((unsigned long long)(d - last_disk) * 100 / dt);
    net_kbps = (unsigned)((unsigned long long)(n - last_net) * 8 * 100 / dt);
    last_disk = d; last_net = n; last_samp = now;
    push(h_cpu, cpu_pct); push(h_mem, mem_pct); push(h_disk, disk_kibs); push(h_net, net_kbps);
    push(h_scpu, has_sel ? sel_row.cpu_x10 : 0); push(h_smem, has_sel ? sel_row.mem_kib : 0);
}
static void refresh(void) {
    count = svc(OP_REFRESH, 0, 0); if (count < 0) count = 0;
    svc(OP_SUM, 0, &sum);
    int found = 0, idx = -1;
    for (int i = 0; i < count; i++) { tm_row_t t; if (svc(OP_ROW, i, &t) == 0 && t.pid == sel_pid) { found = 1; idx = i; sel_row = t; } }
    if (!found) sel_pid = -1;
    has_sel = found;
    if (idx >= 0) { if (idx < scroll) scroll = idx; if (idx >= scroll + ROWS) scroll = idx - ROWS + 1; }
    if (scroll > count - ROWS) scroll = count > ROWS ? count - ROWS : 0;
    for (int i = 0; i < ROWS; i++) if (svc(OP_ROW, scroll + i, &rows[i]) != 0) rows[i].pid = -1;
    dirty = 1;
}
static int sel_index(void) { for (int i = 0; i < count; i++) { tm_row_t t; if (svc(OP_ROW, i, &t) == 0 && t.pid == sel_pid) return i; } return -1; }
static void select_idx(int i) {
    tm_row_t t; if (i < 0 || i >= count || svc(OP_ROW, i, &t) != 0) return;
    if (t.pid != sel_pid) { for (int k = 0; k < HN; k++) h_scpu[k] = h_smem[k] = 0; }
    sel_pid = t.pid; snprintf(sel_name, sizeof sel_name, "%s", t.name);
    if (i < scroll) scroll = i;
    if (i >= scroll + ROWS) scroll = i - ROWS + 1;
    refresh();
}
static void set_sort(int col) {
    if (KEYOF[col] < 0) return;
    if (sort_col == col) sort_desc = !sort_desc; else { sort_col = col; sort_desc = col == 2 || col == 3; }
    svc(OP_SORT, KEYOF[col] | (sort_desc << 8), 0); refresh();
}
static void set_filter(void) { svc(OP_FILTER, 0, filter); scroll = 0; refresh(); }

/* ---- vector glyphs built from rounded rects (no icon assets, recoloured by the theme) ---- */
static void glyph(int k, int x, int y, unsigned c, unsigned bg) {
    switch (k) {
    case G_CPU: fill_round(x + 3, y + 3, 10, 10, 2, c); fill_round(x + 6, y + 6, 4, 4, 1, bg);
        for (int i = 0; i < 3; i++) { fill_rect(x + 4 + i * 3, y, 1, 3, c); fill_rect(x + 4 + i * 3, y + 13, 1, 3, c); fill_rect(x, y + 4 + i * 3, 3, 1, c); fill_rect(x + 13, y + 4 + i * 3, 3, 1, c); } break;
    case G_MEM: fill_round(x, y + 4, 16, 8, 2, c); fill_rect(x + 2, y + 12, 2, 3, c); fill_rect(x + 6, y + 12, 2, 3, c); fill_rect(x + 10, y + 12, 2, 3, c); fill_rect(x + 3, y + 6, 10, 2, bg); break;
    case G_DISK: fill_round(x, y + 3, 16, 10, 3, c); fill_round(x + 2, y + 5, 12, 4, 1, bg); fill_round(x + 11, y + 10, 3, 2, 1, bg); break;
    case G_NET: fill_round(x, y, 16, 16, 8, c); fill_round(x + 2, y + 2, 12, 12, 6, bg); fill_rect(x + 7, y, 2, 16, c); fill_rect(x, y + 7, 16, 2, c); break;
    case G_GRID: fill_round(x + 1, y + 1, 6, 6, 2, c); fill_round(x + 9, y + 1, 6, 6, 2, c); fill_round(x + 1, y + 9, 6, 6, 2, c); fill_round(x + 9, y + 9, 6, 6, 2, c); break;
    case G_PULSE: fill_rect(x + 1, y + 8, 3, 2, c); fill_rect(x + 4, y + 3, 2, 8, c); fill_rect(x + 6, y + 8, 2, 6, c); fill_rect(x + 8, y + 5, 2, 9, c); fill_rect(x + 10, y + 9, 5, 2, c); break;
    case G_CLOCK: fill_round(x, y, 16, 16, 8, c); fill_round(x + 2, y + 2, 12, 12, 6, bg); fill_rect(x + 7, y + 4, 2, 5, c); fill_rect(x + 7, y + 8, 4, 2, c); break;
    case G_ROCKET: fill_round(x + 5, y, 6, 12, 3, c); fill_round(x + 2, y + 8, 4, 6, 1, c); fill_round(x + 10, y + 8, 4, 6, 1, c); fill_round(x + 7, y + 4, 2, 3, 1, bg); fill_rect(x + 7, y + 13, 2, 3, c); break;
    case G_USER: fill_round(x + 4, y, 8, 8, 4, c); fill_round(x + 1, y + 9, 14, 7, 4, c); break;
    case G_LIST: for (int i = 0; i < 3; i++) { fill_rect(x, y + 2 + i * 5, 3, 2, c); fill_rect(x + 5, y + 2 + i * 5, 11, 2, c); } break;
    case G_GEAR: fill_round(x + 1, y + 1, 14, 14, 5, c); fill_round(x + 5, y + 5, 6, 6, 3, bg); fill_rect(x + 7, y - 1, 2, 3, c); fill_rect(x + 7, y + 14, 2, 3, c); fill_rect(x - 1, y + 7, 3, 2, c); fill_rect(x + 14, y + 7, 3, 2, c); break;
    case G_SEARCH: fill_round(x, y, 11, 11, 5, c); fill_round(x + 2, y + 2, 7, 7, 3, bg); fill_round(x + 9, y + 10, 5, 3, 1, c); break;
    default: fill_round(x, y, 16, 16, 8, c); fill_round(x + 2, y + 2, 12, 12, 6, bg); fill_rect(x + 7, y + 7, 2, 5, c); fill_rect(x + 7, y + 4, 2, 2, c); break;
    }
}
static unsigned side_bg(void) { return ui_mix(T_SURFACE, T_PAPER, 110); }
static void side_item(int i) {
    ui_rect_t r = side_r(i); int sel = i == page && i != P_SETTINGS, hv = hot(r);
    unsigned bg = side_bg(), hi = ui_mix(bg, UI_ACC, 56), cur = sel ? hi : hv ? ui_mix(bg, T_TEXT, 14) : bg;
    if (sel || hv) fill_round(r.x, r.y, r.w, r.h, T_R_CTRL, cur);
    if (sel) fill_round(r.x, r.y + 9, 3, r.h - 18, 1, UI_ACC);
    unsigned ic = sel ? UI_ACC : hv ? T_TEXT : T_MUTED;
    if (compact) glyph(SIDEG[i], r.x + (r.w - 16) / 2, r.y + 10, ic, cur);
    else { glyph(SIDEG[i], r.x + 14, r.y + 10, ic, cur); draw_text(r.x + 42, r.y + (r.h - 18) / 2, SIDE[i], sel ? T_TEXT : hv ? T_TEXT : T_MUTED, sel ? FACE_BOLD : FACE_BODY); }
}
static void sidebar(void) {
    fill_rect(0, 0, SBW, WH - 28, side_bg());
    fill_rect(SBW - 1, 0, 1, WH - 28, T_BORDER);
    if (brand) {
        fill_round(compact ? (SBW - 30) / 2 : 14, 14, 30, 30, 9, UI_ACC); fill_round((compact ? (SBW - 30) / 2 : 14) + 9, 23, 12, 12, 6, UI_ON);
        if (!compact) { draw_text(54, 12, "SaarOS", T_MUTED, FACE_BODY); draw_text(54, 28, "Task Manager", T_TEXT, FACE_BOLD); }
    }
    for (int i = 0; i < NSIDE; i++) side_item(i);
    ui_rect_t d = side_r(P_SETTINGS); fill_rect(d.x + 4, d.y - 8, d.w - 8, 1, T_BORDER);
}

/* line + area graph. v[0..n-1] oldest -> newest, scaled 0..maxv. Horizontal grid lines at 25/50/75 %. Sample count adapts to the width so the
 * line always fills the plot. */
static void graph(int x, int y, int w, int h, const unsigned *v, int n, unsigned col, unsigned bg, unsigned maxv, int grid) {
    if (maxv < 1) maxv = 1;
    unsigned gl = ui_mix(bg, T_TEXT, 22);
    if (grid) for (int g = 1; g < 4; g++) fill_rect(x, y + h * g / 4, w, 1, gl);
    fill_rect(x, y + h - 1, w, 1, ui_mix(bg, T_TEXT, 40));
    int ne = clampi(w / 4, 8, n), step = w / (ne - 1); if (step < 1) step = 1;
    int ox = x + (w - step * (ne - 1)) / 2, prev = -1;
    const unsigned *s = v + n - ne;
    unsigned fillc = ui_mix(bg, col, 64);
    for (int i = 0; i < ne; i++) {
        unsigned val = s[i] > maxv ? maxv : s[i];
        int hh = (int)((unsigned long long)val * (unsigned)(h - 4) / maxv), px = ox + i * step, top = y + (h - 3) - hh;
        if (hh > 0) fill_rect(px, top + 2, step, hh + 1, fillc);
        fill_rect(px, top, step + 1, 2, col);
        if (prev >= 0 && prev != top) { int a = prev < top ? prev : top, d = prev < top ? top - prev : prev - top; fill_rect(px, a, 2, d + 2, col); }
        prev = top;
    }
}
static void stat_card(int x, int y, int w, int h, int gk, const char *label, const char *val, const char *sub, const unsigned *hist, unsigned col, unsigned maxv) {
    unsigned tint = ui_mix(T_SURFACE2, col, 60);
    ui_card(R(x, y, w, h));
    fill_round(x + 12, y + 12, 28, 28, 9, tint); glyph(gk, x + 18, y + 18, col, tint);
    draw_text(x + 48, y + 14, label, T_MUTED, FACE_BOLD);
    if (h >= 100) {
        draw_text(x + 14, y + 42, val, T_TEXT, FACE_LARGE);
        { char e[56]; ui_ellipsize(e, sizeof e, sub, w - 28, FACE_BODY); draw_text(x + 14, y + 68, e, T_MUTED, FACE_BODY); }
        graph(x + 14, y + 90, w - 28, h - 98, hist, HN, col, T_SURFACE2, maxv, 0);
    } else if (h >= 96) {                                             /* medium card: value left, graph right */
        draw_text(x + 14, y + 42, val, T_TEXT, FACE_LARGE);
        { char e[56]; ui_ellipsize(e, sizeof e, sub, w - 28, FACE_BODY); draw_text(x + 14, y + h - 22, e, T_MUTED, FACE_BODY); }
        int gx = x + 14 + text_width(val, FACE_LARGE) + 12, gw = x + w - 12 - gx;
        if (gw >= 40) graph(gx, y + 42, gw, h - 68, hist, HN, col, T_SURFACE2, maxv, 0);
    } else {                                                          /* narrow window: value in the header row, detail + graph below */
        draw_text(x + w - 14 - text_width(val, FACE_LARGE), y + 10, val, T_TEXT, FACE_LARGE);
        char e[56]; ui_ellipsize(e, sizeof e, sub, w / 2, FACE_BODY); draw_text(x + 14, y + 46, e, T_MUTED, FACE_BODY);
        int gx = x + 14 + text_width(e, FACE_BODY) + 12, gw = x + w - 12 - gx;
        if (gw >= 40) graph(gx, y + 44, gw, 20, hist, HN, col, T_SURFACE2, maxv, 0);
    }
}
static unsigned proc_col(const char *n) {
    unsigned h = 0; for (int i = 0; n[i]; i++) h = h * 31 + (unsigned char)n[i];
    switch (h % 6) { case 0: return UI_ACC; case 1: return T_INFO; case 2: return T_SUCCESS; case 3: return T_WARNING; case 4: return UI_COMP; default: return UI_COMP2; }
}
static void proc_icon(int x, int y, int s, const char *name) {
    unsigned c = proc_col(name); char ch[2] = { name[0] >= 'a' && name[0] <= 'z' ? (char)(name[0] - 32) : name[0], 0 };
    if (!ch[0]) ch[0] = '?';
    unsigned bg = ui_mix(T_SURFACE2, c, 62);
    fill_round(x, y, s, s, s / 4 + 1, bg);
    draw_text(x + (s - text_width(ch, FACE_BOLD)) / 2, y + (s - 18) / 2, ch, c, FACE_BOLD);
}
static void pill(int x, int y, const char *s, unsigned col) {
    int w = text_width(s, FACE_BODY) + 18;
    fill_round(x, y, w, 20, 10, ui_mix(T_SURFACE2, col, 54));
    draw_text(x + 9, y + 1, s, col, FACE_BODY);
}
static void title_row(int y, const char *t, const char *sub, int maxx) {
    draw_text(CX, y - 1, t, T_TEXT, FACE_LARGE);
    int sx = CX + text_width(t, FACE_LARGE) + 12;
    if (sub && sx + text_width(sub, FACE_BODY) <= maxx) draw_text(sx, y + 6, sub, T_MUTED, FACE_BODY);
}

static void page_processes(void) {
    char a[64], b[40];
    int gap = 12, cw = (CW - (card_cols - 1) * gap) / card_cols;
    snprintf(a, sizeof a, "%u%%", cpu_pct); snprintf(b, sizeof b, "%u process%s", sum.procs, sum.procs == 1 ? "" : "es");
    stat_card(CX, 52, cw, card_h, G_CPU, "CPU", a, b, h_cpu, UI_ACC, 100);
    { char u[24], t[24], s[56]; snprintf(a, sizeof a, "%u%%", mem_pct); fmt_mem(u, mem_used_kib); fmt_mem(t, mem_total_kib); if (mem_total_kib < 1048576u) snprintf(s, sizeof s, "%u / %u MB", mem_used_kib >> 10, mem_total_kib >> 10); else snprintf(s, sizeof s, "%s / %s", u, t);
      stat_card(CX + cw + gap, 52, cw, card_h, G_MEM, "Memory", a, s, h_mem, UI_ACC2, 100); }
    { int c2 = card_cols == 4 ? 2 : 0, y2 = card_cols == 4 ? 52 : 52 + card_h + 10;
      fmt_disk(a, disk_kibs); stat_card(CX + c2 * (cw + gap), y2, cw, card_h, G_DISK, "Disk", a, "read throughput", h_disk, T_SUCCESS, vmax(h_disk, HN));
      fmt_net(a, net_kbps); stat_card(CX + (c2 + 1) * (cw + gap), y2, cw, card_h, G_NET, "Network", a, "received + sent", h_net, T_WARNING, vmax(h_net, HN)); }

    title_row(head_y, "Processes", "Live from the kernel", end_r().x - 8);
    ui_button(end_r(), "End Task", UI_BTN_DANGER, hot(end_r()), sel_pid >= 0);
    ui_button(run_r(), "Run New Task", UI_BTN, hot(run_r()), 1);
    ui_card(R(CX, TY, CW, 30 + ROWS * RH + 8));
    for (int c = 0; c < 7; c++) if (colvis[c]) {
        char h[24]; snprintf(h, sizeof h, "%s%s", COLS[c], sort_col == c ? (sort_desc ? "  v" : "  ^") : "");
        draw_text(CX + colx[c], TY + 6, h, sort_col == c ? UI_ACC : T_MUTED, FACE_BOLD);
    }
    fill_rect(CX + 10, TY + 29, CW - 20, 1, T_BORDER);
    if (count == 0) ui_state(R(CX, TY + 30, CW, ROWS * RH), "No matching processes", "Try a different name or PID", T_FAINT);
    int namew = CX + colx[next_vis(0)] - (CX + colx[0]) - 28 - 10;
    for (int i = 0; i < ROWS && rows[i].pid >= 0 && i < count - scroll; i++) {
        ui_rect_t r = row_r(i); tm_row_t *t = &rows[i]; char n[40];
        int isel = t->pid == sel_pid, hv = hot(r);
        if (isel) { fill_round(r.x, r.y, r.w, r.h - 2, 8, ui_mix(T_SURFACE2, UI_ACC, 52)); fill_round(r.x + 1, r.y + 6, 3, r.h - 14, 1, UI_ACC); }
        else if (hv) fill_round(r.x, r.y, r.w, r.h - 2, 8, ui_mix(T_SURFACE2, T_TEXT, 14));
        int ty = r.y + 5;
        proc_icon(CX + colx[0], r.y + 3, 20, t->name);
        ui_ellipsize(n, sizeof n, t->name, namew, FACE_BODY); draw_text(CX + colx[0] + 28, ty, n, T_TEXT, isel ? FACE_BOLD : FACE_BODY);
        pill(CX + colx[1], r.y + 3, t->state_str, t->state == 2 ? T_SUCCESS : t->state == 5 ? T_ERROR : T_MUTED);
        snprintf(a, sizeof a, "%u.%u%%", t->cpu_x10 / 10, t->cpu_x10 % 10);
        draw_text(CX + colx[2], ty, a, t->cpu_x10 >= 800 ? T_ERROR : t->cpu_x10 >= 500 ? T_WARNING : T_TEXT, FACE_BODY);
        ui_kib(a, t->mem_kib); draw_text(CX + colx[3], ty, a, T_TEXT, FACE_BODY);
        if (colvis[4]) draw_text(CX + colx[4], ty, "-", T_FAINT, FACE_BODY);
        if (colvis[5]) draw_text(CX + colx[5], ty, "-", T_FAINT, FACE_BODY);
        snprintf(a, sizeof a, "%d", t->pid); draw_text(CX + colx[6], ty, a, T_MUTED, FACE_BODY);
    }
    if (count > ROWS) ui_scrollbar(CX + CW - 11, TY + 34, ROWS * RH - 6, count, ROWS, scroll);

    if (!show_detail) return;
    ui_card(R(CX, DY, CW, 56));
    if (!has_sel) { draw_text(CX + 16, DY + 18, "Select a process to see its details", T_MUTED, FACE_BODY); return; }
    proc_icon(CX + 12, DY + 10, 36, sel_row.name);
    int lw = clampi(CW / 4, 110, 190), gx = CX + 58 + lw + 12, avail = CX + CW - 140 - 12 - 12 - gx, two = avail >= 248, gw = two ? (avail - 16) / 2 : avail;   /* one graph when two would crowd their labels */
    ui_ellipsize(a, sizeof a, sel_row.name, lw, FACE_BOLD); draw_text(CX + 58, DY + 8, a, T_TEXT, FACE_BOLD);
    snprintf(a, sizeof a, "PID %d  -  %u thread%s", sel_row.pid, sel_row.nthr ? (unsigned)sel_row.nthr : 1u, sel_row.nthr > 1 ? "s" : "");
    { char e[40]; ui_ellipsize(e, sizeof e, a, lw, FACE_BODY); draw_text(CX + 58, DY + 30, e, T_MUTED, FACE_BODY); }
    if (gw >= 70) {
        unsigned mx = vmax(h_scpu, HN);
        draw_text(gx, DY + 6, "CPU", T_MUTED, FACE_BODY);
        snprintf(a, sizeof a, "%u.%u%%", sel_row.cpu_x10 / 10, sel_row.cpu_x10 % 10); draw_text(gx + gw - text_width(a, FACE_BODY), DY + 6, a, T_TEXT, FACE_BOLD);
        graph(gx, DY + 28, gw, 22, h_scpu, HN, UI_ACC, T_SURFACE2, mx < 10 ? 10 : mx, 0);
      if (two) {
        int mx2 = gx + gw + 16;
        draw_text(mx2, DY + 6, "Memory", T_MUTED, FACE_BODY);
        ui_kib(a, sel_row.mem_kib); draw_text(mx2 + gw - text_width(a, FACE_BODY), DY + 6, a, T_TEXT, FACE_BOLD);
        graph(mx2, DY + 28, gw, 22, h_smem, HN, UI_ACC2, T_SURFACE2, vmax(h_smem, HN), 0);
      }
    }
    ui_button(files_r(), "Open Files", UI_BTN, hot(files_r()), 1);
    ui_button(props_r(), "Properties", UI_BTN, hot(props_r()), 1);
}

/* big graph panel with axis labels (Performance page) */
static void big_panel(int x, int y, int w, int h, int gk, const char *label, const char *val, const char *sub, const unsigned *hist, unsigned col, unsigned maxv, const char *top, const char *mid) {
    unsigned tint = ui_mix(T_SURFACE2, col, 60);
    ui_card(R(x, y, w, h));
    fill_round(x + 14, y + 14, 32, 32, 10, tint); glyph(gk, x + 22, y + 22, col, tint);
    draw_text(x + 56, y + 12, label, T_TEXT, FACE_BOLD);
    { char e[64]; ui_ellipsize(e, sizeof e, sub, w - 56 - 14 - text_width(val, FACE_LARGE) - 16, FACE_BODY); draw_text(x + 56, y + 30, e, T_MUTED, FACE_BODY); }
    draw_text(x + w - 16 - text_width(val, FACE_LARGE), y + 14, val, T_TEXT, FACE_LARGE);
    int gx = x + 74, gy = y + 62, gw = w - 74 - 16, gh = h - 62 - 30;
    if (gh < 30) return;
    graph(gx, gy, gw, gh, hist, HN, col, T_SURFACE2, maxv, 1);
    draw_text(gx - 8 - text_width(top, FACE_BODY), gy - 8, top, T_FAINT, FACE_BODY);
    draw_text(gx - 8 - text_width(mid, FACE_BODY), gy + gh / 2 - 9, mid, T_FAINT, FACE_BODY);
    draw_text(gx - 8 - text_width("0", FACE_BODY), gy + gh - 18, "0", T_FAINT, FACE_BODY);
    draw_text(gx, gy + gh + 6, "60 s ago", T_FAINT, FACE_BODY);
    draw_text(gx + gw - text_width("now", FACE_BODY), gy + gh + 6, "now", T_FAINT, FACE_BODY);
}
static void page_perf(void) {
    char a[64], b[56], u[24], t[24], lt[24], lm[24];
    int gap = 12, w = (CW - gap) / 2, y0 = 96, h = (WH - 28 - 12 - y0 - gap) / 2, y2 = y0 + h + gap;
    title_row(58, "Performance", "Last 60 seconds", CX + CW);
    snprintf(a, sizeof a, "%u%%", cpu_pct); snprintf(b, sizeof b, "%u process%s, %u running", sum.procs, sum.procs == 1 ? "" : "es", sum.running);
    big_panel(CX, y0, w, h, G_CPU, "CPU", a, b, h_cpu, UI_ACC, 100, "100%", "50%");
    snprintf(a, sizeof a, "%u%%", mem_pct); fmt_mem(u, mem_used_kib); fmt_mem(t, mem_total_kib); if (mem_total_kib < 1048576u) snprintf(b, sizeof b, "%u / %u MB in use", mem_used_kib >> 10, mem_total_kib >> 10); else snprintf(b, sizeof b, "%s / %s in use", u, t);
    big_panel(CX + w + gap, y0, w, h, G_MEM, "Memory", a, b, h_mem, UI_ACC2, 100, "100%", "50%");
    { unsigned mxd = vmax(h_disk, HN); if (mxd < 10) mxd = 10; fmt_disk(a, disk_kibs); fmt_disk(lt, mxd); fmt_disk(lm, mxd / 2);
      big_panel(CX, y2, w, h, G_DISK, "Disk", a, "read throughput", h_disk, T_SUCCESS, mxd, lt, lm); }
    { unsigned mxn = vmax(h_net, HN); if (mxn < 10) mxn = 10; fmt_net(a, net_kbps); fmt_net(lt, mxn); fmt_net(lm, mxn / 2);
      big_panel(CX + w + gap, y2, w, h, G_NET, "Network", a, "received + sent", h_net, T_WARNING, mxn, lt, lm); }
}
static void page_empty(int p) {
    ui_rect_t r = R(CX, 96, CW, WH - 28 - 12 - 96);
    title_row(58, SIDE[p], 0, CX + CW);
    ui_card(r);
    int cx = CX + CW / 2, cy = r.y + r.h / 2 - 24;
    unsigned tint = ui_mix(T_SURFACE2, UI_ACC, 56);
    fill_round(cx - 28, cy - 28, 56, 56, 18, tint); glyph(SIDEG[p], cx - 8, cy - 8, UI_ACC, tint);
    draw_text(cx - text_width(SIDE[p], FACE_BOLD) / 2, cy + 40, SIDE[p], T_TEXT, FACE_BOLD);
    draw_text(cx - text_width("Not available yet", FACE_BODY) / 2, cy + 62, "Not available yet", T_MUTED, FACE_BODY);
}

static void draw(void) {
    char a[64];
    fill_rect(0, 0, WW, WH, T_SURFACE);
    sidebar();
    ui_rect_t s = search_r();
    fill_round(s.x, s.y, s.w, s.h, T_R_CTRL, T_BORDER); fill_round(s.x + 1, s.y + 1, s.w - 2, s.h - 2, T_R_CTRL - 1, T_PAPER);
    glyph(G_SEARCH, s.x + 14, s.y + 11, T_MUTED, T_PAPER);
    if (filter[0]) draw_text(s.x + 40, s.y + 8, filter, T_TEXT, FACE_BODY); else draw_text(s.x + 40, s.y + 8, "Search processes or PID...", T_FAINT, FACE_BODY);
    if (page == P_PROC && ((ticks() / 50) & 1) && !dialog) fill_rect(s.x + 40 + (filter[0] ? text_width(filter, FACE_BODY) + 1 : 0), s.y + 8, 2, 18, UI_ACC);
    if (page == P_PROC) page_processes();
    else if (page == P_PERF) page_perf();
    else page_empty(page == P_SETTINGS ? P_ABOUT : page);
    snprintf(a, sizeof a, "%d process%s", count, count == 1 ? "" : "es");
    ui_status_bar(0, WH - 28, WW, a, status, T_MUTED);
    if (dialog == D_END) {
        char l1[64]; snprintf(l1, sizeof l1, "%s (PID %d)", sel_name, sel_pid);
        dlg = ui_dialog(WW, WH, "End task?", l1, "Unsaved work in it will be lost.", 0, "End task", "Cancel", 1);
    } else if (dialog == D_RUN) {
        dlg = ui_dialog(WW, WH, "Run new task", "App name: notepad, calc, settings, files", 0, runbuf, "Run", "Cancel", 0);
    } else if (dialog == D_PROPS && has_sel) {
        char l1[64], l2[64], m[24];
        snprintf(l1, sizeof l1, "PID %d   Parent %d   %s", sel_row.pid, sel_row.ppid, sel_row.native ? "Native" : "Linux");
        ui_kib(m, sel_row.mem_kib); snprintf(l2, sizeof l2, "Heap %s   CPU %u.%u%%", m, sel_row.cpu_x10 / 10, sel_row.cpu_x10 % 10);
        dlg = ui_dialog(WW, WH, sel_row.name, l1, l2, 0, "Close", 0, 0);
    } else if (dialog == D_PROPS) dialog = D_NONE;
}
static void do_kill(void) {
    int r = svc(OP_KILL, sel_pid, 0);
    if (r == 0) snprintf(status, sizeof status, "Ended %s", sel_name);
    else if (r == -4) snprintf(status, sizeof status, "Protected process");
    else snprintf(status, sizeof status, "Process already gone");
    dialog = D_NONE; refresh();
}
static void do_run(void) {
    if (!runbuf[0]) { dialog = D_NONE; dirty = 1; return; }
    if (sys_launch(runbuf, 0) == 0) snprintf(status, sizeof status, "Starting %s", runbuf);
    else snprintf(status, sizeof status, "Unknown app: %s", runbuf);
    runbuf[0] = 0; dialog = D_NONE; dirty = 1;
}
/* what the pointer is over (rows, buttons, sidebar, headers): a change repaints the hover state */
static int hover_id(int x, int y) {
    if (dialog) return 1000 + (ui_in(dlg.ok, x, y) ? 1 : dlg.cancel.w && ui_in(dlg.cancel, x, y) ? 2 : 0);
    for (int i = 0; i < NSIDE; i++) if (ui_in(side_r(i), x, y)) return i;
    if (page != P_PROC) return -1;
    if (ui_in(end_r(), x, y)) return 20;
    if (ui_in(run_r(), x, y)) return 21;
    if (show_detail && has_sel && ui_in(files_r(), x, y)) return 22;
    if (show_detail && has_sel && ui_in(props_r(), x, y)) return 23;
    for (int i = 0; i < ROWS && i < count - scroll; i++) if (ui_in(row_r(i), x, y)) return 100 + i;
    return -1;
}
static void click(int x, int y, int right) {
    if (dialog) {
        if (right) return;
        if (ui_in(dlg.ok, x, y)) { if (dialog == D_END) do_kill(); else if (dialog == D_RUN) do_run(); else { dialog = D_NONE; dirty = 1; } }
        else if (dlg.cancel.w && ui_in(dlg.cancel, x, y)) { dialog = D_NONE; dirty = 1; }
        return;
    }
    if (right) return;
    for (int i = 0; i < NSIDE; i++) if (ui_in(side_r(i), x, y)) {
        if (i == P_SETTINGS) { snprintf(status, sizeof status, "%s", sys_launch("settings", 0) == 0 ? "Opening Settings" : "Could not open Settings"); }
        else page = i;
        dirty = 1; return;
    }
    if (page != P_PROC) return;
    if (ui_in(end_r(), x, y) && sel_pid >= 0) { dialog = D_END; dirty = 1; return; }
    if (ui_in(run_r(), x, y)) { dialog = D_RUN; runbuf[0] = 0; dirty = 1; return; }
    if (show_detail && has_sel && ui_in(props_r(), x, y)) { dialog = D_PROPS; dirty = 1; return; }
    if (show_detail && has_sel && ui_in(files_r(), x, y)) { snprintf(status, sizeof status, "%s", sys_launch("files", 0) == 0 ? "Opening Files" : "Could not open Files"); dirty = 1; return; }
    for (int c = 0; c < 7; c++) if (colvis[c] && ui_in(hdr_r(c), x, y)) { set_sort(c); return; }
    for (int i = 0; i < ROWS && i < count - scroll; i++) if (ui_in(row_r(i), x, y)) { select_idx(scroll + i); return; }
}
static void key(int k) {
    if (dialog == D_END) { if (k == 27) { dialog = D_NONE; dirty = 1; } else if (k == '\n') do_kill(); return; }
    if (dialog == D_PROPS) { if (k == 27 || k == '\n') { dialog = D_NONE; dirty = 1; } return; }
    if (dialog == D_RUN) {
        int n = (int)strlen(runbuf);
        if (k == 27) { dialog = D_NONE; dirty = 1; }
        else if (k == '\n') do_run();
        else if (k == '\b') { if (n) runbuf[n - 1] = 0; dirty = 1; }
        else if (k >= 32 && k < 127 && n < 12) { runbuf[n] = (char)k; runbuf[n + 1] = 0; dirty = 1; }
        return;
    }
    if (page != P_PROC) return;
    if (k == KEY_UP || k == KEY_DOWN) { int i = sel_index(); select_idx(k == KEY_UP ? (i < 0 ? 0 : i - 1) : i + 1); }
    else if (k == 127 && sel_pid >= 0) { dialog = D_END; dirty = 1; }
    else if (k == '\b') { int n = (int)strlen(filter); if (n) { filter[n - 1] = 0; set_filter(); } }
    else if (k >= 32 && k < 127) { int n = (int)strlen(filter); if (n < 24) { filter[n] = (char)k; filter[n + 1] = 0; set_filter(); } }
}
int main(void) {
    int dw = hw_control(HW_DISPLAY_W, 0), dh = hw_control(HW_DISPLAY_H, 0);       /* open as large as the desktop comfortably allows (cap 900x560) */
    if (dw > 0 && dh > 0) { WW = clampi(dw - 100, 620, 900); WH = clampi(dh - 190, 440, 560); }
    layout();
    if (win_create(WW, WH, "Task Manager") < 0) { puts("taskmgr: needs the desktop (run 'gui')\n"); return 1; }
    if (svc(OP_REFRESH, 0, 0) < 0) snprintf(status, sizeof status, "Task engine not built in");
    sample(); refresh();
    unsigned last_ref = ticks(), last_draw = last_ref;
    for (;;) {
        event_t e; int t = get_event(&e, 0), idle = t == EV_NONE;
        if (t == EV_CLOSE) return 0;
        if (t == EV_MOUSE_DOWN) click(e.a, e.b, 0);
        else if (t == EV_MOUSE_RIGHT) click(e.a, e.b, 1);
        else if (t == EV_MOUSE_MOVE) { hmx = e.a; hmy = e.b; int k = hover_id(hmx, hmy); if (k != hover_key) { hover_key = k; dirty = 1; } }
        else if (t == EV_KEY) key(e.a);
        if (ticks() - last_ref >= 100) { sample(); refresh(); last_ref = ticks(); }
        if (dirty || ticks() - last_draw >= 50) { draw(); dirty = 0; last_draw = ticks(); }
        if (idle) sleep_ms(10);
    }
}
