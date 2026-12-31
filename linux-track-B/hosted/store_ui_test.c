/* Harness: real host_store.c + pkg_helper.c + store_ui.c (included to reach statics), stubbed graphics/window layer, scripted clicks. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include "theme_engine.h"
theme_pal_t th_pal = { 0x8B9CFF, 0x121218, 0xB4C0FF, 0xFFC86B, 0xFFE0A8, 0x15161C, 0x1E1F27, 0x2A2B35, 0x3B3C4A, 0x2E2F3A, 0x0E0F14, 0xF0F0F5, 0x989AAB, 0x8588A0 };   /* default theme palette: the test does not run the engine */
int theme_contrast_x100(uint32_t a, uint32_t b) { (void)a; (void)b; return 2100; }
int theme_light(void) { return 0; }
#include "store_ui.c"
#include "host_store.c"
#include "pkg_helper.c"

uint32_t th_acc = 0x632EE8, th_acc2 = 0x9D7CF1, th_on = 0xF4F0FF;
static uint32_t canvas[760 * 480]; static int fails, ev_n, ev_cap; static gui_event_t evq[64]; static int notes; static char last_note[64], launched[120];
int gui_ext_open(const char *n, const char *t, int w, int h) { return 0; }
uint32_t *gui_ext_canvas(int s, int *w, int *h) { if (w) *w = 760; if (h) *h = 480; return canvas; }
bool gui_ext_event(int s, gui_event_t *e) { if (ev_n < ev_cap) { *e = evq[ev_n++]; return true; } return false; }
void gui_ext_dirty(void) {} void gui_ext_close(int s) {} bool gui_ext_focused(int s) { return true; }
int gui_ext_max_w(void) { return 1000; } int gui_ext_max_h(void) { return 700; }
void gfx_target(uint32_t *b, uint32_t w, uint32_t h) {} void gfx_rect(int x, int y, int w, int h, uint32_t c) {}
void gfx_rrect(int x, int y, int w, int h, int r, uint32_t c, int a, int k) {} void gfx_rrect_ring(int x, int y, int w, int h, int r, int t, uint32_t c, int a) {}
void gfx_rrect_grad(int x, int y, int w, int h, int r, uint32_t t, uint32_t b, int a, int k) {} void gfx_line(int a, int b, int c, int d, uint32_t col, int al) {} void gfx_blit_argb(int x, int y, int w, int h, const uint32_t *s) {}
void gfx_text_aa(int x, int y, const char *s, uint32_t c, int f) {} int gfx_text_width(const char *s, int f) { return (int)strlen(s) * 8; }
int wlhost_launch(const char *w) { snprintf(launched, sizeof launched, "%s", w); return 0; }
void notify_post(const char *a, const char *t, const char *b) { notes++; snprintf(last_note, sizeof last_note, "%s", t); }
#define CK(c, m) do { int ok_ = (c); printf("%s %s\n", ok_ ? "PASS" : "FAIL", m); if (!ok_) fails++; } while (0)
static void click(int x, int y) { evq[0] = (gui_event_t){ EV_MOUSE_MOVE, x, y, 0 }; evq[1] = (gui_event_t){ EV_MOUSE_DOWN, x, y, 0 }; ev_n = 0; ev_cap = 2; store_ui_pump(); ev_cap = 0; ev_n = 0; }
static void key(int c) { evq[0] = (gui_event_t){ EV_KEY, c, 0, 0 }; ev_n = 0; ev_cap = 1; store_ui_pump(); ev_cap = 0; ev_n = 0; }
static int hit_find(int kind, int arg) { for (int k = nhit - 1; k >= 0; k--) if (hit[k].kind == kind && hit[k].arg == arg) return k; return -1; }
static void click_kind(int kind, int arg) { int k = hit_find(kind, arg); for (int t = 0; k < 0 && t < 40; t++) { key(KEY_DOWN); k = hit_find(kind, arg); } if (k < 0) { printf("FAIL no hit kind=%d arg=%d\n", kind, arg); fails++; return; } int y = hit[k].y + hit[k].h / 2; if (y < NAV_H + 2 && kind != H_NAV && kind != H_SEARCH) y = NAV_H + 2; click(hit[k].x + hit[k].w / 2, y); }
static int find(const char *id) { for (int i = 0; i < host_store_count(); i++) if (!strcmp(host_store_id(i), id)) return i; return -1; }
static int any_busy(void) { for (int i = 0; i < host_store_count(); i++) if (host_store_state(i) == 2) return 1; return 0; }
static void wait_job(void) { for (int i = 0; i < 300; i++) { host_store_poll(); if (!any_busy()) return; usleep(20000); } }

int main(void) {
    system("rm -rf /tmp/ut && mkdir -p /tmp/ut/app");
    FILE *f = fopen("/tmp/ut/client.sh", "w");   /* fake saaros-pkg client: logs, then creates/removes the app dir */
    fputs("#!/bin/bash\necho \"$@\" >> /tmp/ut/calls.log\nif [ \"$2\" = install ]; then mkdir -p /tmp/ut/app/$3; elif [ \"$2\" = remove ]; then rmdir /tmp/ut/app/$3; fi\nexit 0\n", f); fclose(f); chmod("/tmp/ut/client.sh", 0755);
    setenv("SAAROS_STORE_CATALOG", "../rootfs-overlay/usr/local/share/saaros/store.tsv", 1); setenv("SAAROS_FLATPAK_APPDIR", "/tmp/ut/app", 1); setenv("SAAROS_PKG_CLIENT", "/tmp/ut/client.sh", 1);
    CK(host_store_count() == 38, "catalogue loads 38 apps");
    int vlc = find("org.videolan.VLC"), anki = find("net.ankiweb.Anki"); CK(vlc >= 0 && anki >= 0, "ids found");
    CK(!strcmp(host_store_name(vlc), "VLC") && !strcmp(host_store_version(vlc), "3.0.21") && host_store_size_mb(vlc) == 92 && !strcmp(host_store_license(vlc), "GPL-2.0"), "VLC fields parsed (name, version, size, licence)");
    CK(strstr(host_store_permissions(vlc), "--filesystem=home") && !strcmp(host_store_developer(vlc), "VideoLAN") && strstr(host_store_desc(vlc), "Plays everything"), "VLC permissions, developer, description parsed");
    CK(host_store_state(anki) == 0, "Anki starts not installed");
    CK(host_store_remove(anki) == -1, "remove of a not-installed app refused");
    CK(host_store_action(anki) == 0, "install starts a job"); CK(host_store_state(anki) == 2, "state = busy while job runs");
    CK(host_store_action(vlc) == -1, "second job refused while one runs");
    wait_job(); CK(host_store_state(anki) == 1, "after job: Anki installed"); CK(!strcmp(last_note, "App installed"), "notification: App installed");
    CK(host_store_remove(anki) == 0, "remove starts"); wait_job(); CK(host_store_state(anki) == 0, "after remove: not installed"); CK(!strcmp(last_note, "App removed"), "notification: App removed");
    FILE *l = fopen("/tmp/ut/calls.log", "r"); char buf[256] = ""; size_t n = l ? fread(buf, 1, 255, l) : 0; buf[n] = 0; if (l) fclose(l);
    CK(strstr(buf, "client install net.ankiweb.Anki") && strstr(buf, "client remove net.ankiweb.Anki"), "client called with exact install/remove + catalogue id");
    /* helper boundary with the real catalogue */
    int all = 1; for (int i = 0; i < host_store_count(); i++) all &= pkg_valid_id(host_store_id(i)) && pkg_in_catalog(catalog_path(), host_store_id(i));
    CK(all, "all 38 ids pass pkg_valid_id + pkg_in_catalog");
    CK(!pkg_in_catalog(catalog_path(), "org.evil.App") && !pkg_in_catalog(catalog_path(), "org.videolan") && !pkg_valid_id("org.x;rm -rf /.y"), "unlisted / partial / injected ids refused");
    /* UI (web-design layout: top bar, pages, hit areas registered while drawing) */
    mkdir("/tmp/ut/app/org.videolan.VLC", 0755);
    store_ui_open(); CK(view == V_DISCOVER && detail == -1 && nvis == 38, "UI opens on Discover");
    CK(hit_find(H_NAV, V_BROWSE) >= 0 && hit_find(H_NAV, V_INSTALLED) >= 0 && hit_find(H_NAV, V_UPDATES) >= 0 && hit_find(H_SEARCH, 0) >= 0, "top bar: Discover/Browse/Installed/Updates + search registered");
    click_kind(H_NAV, V_BROWSE); CK(view == V_BROWSE && nvis == 38, "Browse lists all 38 apps");
    int first = visible_idx[0]; click_kind(H_APP, first); CK(detail == first, "click on app card opens detail page");
    click_kind(H_BACK, 0); CK(detail == -1 && view == V_BROWSE, "Back returns to Browse");
    click_kind(H_APP, first); key(27); CK(detail == -1, "Esc closes detail");
    for (char *c = "vlc"; *c; c++) key(*c); CK(view == V_BROWSE && nvis == 1 && visible_idx[0] == vlc, "typing 'vlc' filters to 1 app");
    click_kind(H_APP, vlc); CK(detail == vlc, "open VLC detail (installed)");
    click_kind(H_ACT, vlc); CK(!strcmp(launched, "fp:org.videolan.VLC"), "Open launches fp:<id>");
    click_kind(H_REMOVE, vlc); wait_job(); CK(host_store_state(vlc) == 0, "Remove button removes VLC through the client");
    click_kind(H_ACT, vlc); wait_job(); CK(host_store_state(vlc) == 1, "Install button installs VLC again");
    click_kind(H_BACK, 0); key(27); for (int k = 0; k < 3; k++) key('\b'); CK(qlen == 0 && nvis == 38, "clearing search restores 38");
    click_kind(H_NAV, V_INSTALLED); CK(view == V_INSTALLED && nvis == 1 && visible_idx[0] == vlc, "Installed lists only installed (VLC)");
    click_kind(H_NAV, V_UPDATES); CK(view == V_UPDATES && nhit >= 4, "Updates page opens");
    click_kind(H_NAV, V_BROWSE); int want = 0; for (int i = 0; i < host_store_count(); i++) if (!strcmp(host_store_category(i), cats[0])) want++;
    click_kind(H_CHIP, 1); CK(view == V_BROWSE && sel_cat == 1 && nvis == want, "category chip filters Browse");
    click_kind(H_NAV, V_DISCOVER); click_kind(H_CHIP, 2); CK(view == V_BROWSE && sel_cat == 2, "chip on Discover jumps to Browse with that category");
    click_kind(H_NAV, V_DISCOVER); CK(hit_find(H_BROWSE, 0) >= 0, "Discover has 'Browse all apps' action");
    click_kind(H_NAV, V_DISCOVER); key(9); CK(fk == H_NAV && fa == V_DISCOVER, "Tab focuses the first control");
    key(9); key(13); CK(view == V_BROWSE && fk == -1, "Tab + Enter activates the focused control (Browse)");
    click_kind(H_SORT, 1); { bool ok = sort_mode == 1 && nvis > 1; for (int k = 1; k < nvis; k++) ok &= host_store_size_mb(visible_idx[k - 1]) >= host_store_size_mb(visible_idx[k]); CK(ok, "Sort: Size orders largest first"); }
    click_kind(H_SORT, 0); CK(sort_mode == 0, "Sort: A-Z restores catalogue order");
    { int others = 0; for (int k = 0; k < host_store_count(); k++) if (k != vlc && !strcmp(host_store_category(k), host_store_category(vlc))) others++; if (others > 3) others = 3;
      click_kind(H_APP, vlc); for (int t = 0; t < 12; t++) key(KEY_DOWN); int seen = 0; for (int k = 0; k < nhit; k++) if (hit[k].kind == H_APP) seen++; for (int t = 0; t < 12; t++) key(KEY_UP);
      CK(others > 0 && seen == others, "detail shows 'More in <category>' cards"); click_kind(H_BACK, 0); }
    int bad = 0; for (int k = 0; k < nhit; k++) if (hit[k].x < 0 || hit[k].x + hit[k].w > cw) bad++; CK(!bad, "all hit areas inside the window width");
    printf(fails ? "FAILURES: %d\n" : "all passed\n", fails); return fails != 0;
}
