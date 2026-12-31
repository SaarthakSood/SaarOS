/* App store glue for the hosted desktop: reads the catalog, lists installed Flatpak apps, starts installs through the root helper
 * (saaros-pkg client ...) in a child process, and starts installed apps as windows of this desktop (wlhost_launch "fp:<id>"). */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>
#include <signal.h>
#include <sys/wait.h>
#include <stdbool.h>
#include "pkg_helper.h"
int wlhost_launch(const char *what);
void notify_post(const char *app, const char *title, const char *body);
#define MAXAPPS 64
/* store.tsv columns: id, name, category, description, version, size MB, developer, licence, homepage, permissions (comma separated). "-" = not provided.
 * Older 4-column files still load; the extra fields are then empty. The data comes from SaarOS App Store Studio (tools/sync_store_catalog.py). */
static struct { char id[100], name[40], cat[24], desc[100], ver[24], dev[40], lic[24], home[120], perms[160]; int size_mb; bool installed; int busy; } app[MAXAPPS];
static int napps, loaded;
static struct { pid_t pid; int idx; bool removing; } job = { 0, -1, false };
static const char *catalog_path(void) { const char *e = getenv("SAAROS_STORE_CATALOG"); return e ? e : "/usr/local/share/saaros/store.tsv"; }
static const char *app_dir(void) { const char *e = getenv("SAAROS_FLATPAK_APPDIR"); return e ? e : "/var/lib/flatpak/app"; }
/* logos: store-icons.bin (tools/build_store_icons.py). Missing file or missing app -> NULL, the UI draws the letter tile. */
#define ICON_PX 44
static unsigned char *icon_blob; static int nicons, icons_loaded;
static void load_icons(void) {
    if (icons_loaded) return;
    icons_loaded = 1; const char *e = getenv("SAAROS_STORE_ICONS"); FILE *f = fopen(e ? e : "/usr/local/share/saaros/store-icons.bin", "rb"); if (!f) return;
    unsigned char h[8]; if (fread(h, 1, 8, f) != 8 || memcmp(h, "HXI1", 4)) { fclose(f); return; }
    uint32_t n = h[4] | h[5] << 8 | h[6] << 16 | (uint32_t)h[7] << 24; size_t rec = 96 + ICON_PX * ICON_PX * 4; if (n == 0 || n > 512) { fclose(f); return; }
    icon_blob = malloc(rec * n); if (!icon_blob) { fclose(f); return; }
    if (fread(icon_blob, rec, n, f) != n) { free(icon_blob); icon_blob = NULL; fclose(f); return; }
    nicons = (int)n; fclose(f);
}
const uint32_t *host_store_icon(int i);
static void field(char *dst, size_t cap, const char *src) { snprintf(dst, cap, "%s", src && strcmp(src, "-") ? src : ""); }
static void load(void) {
    if (loaded) return;
    loaded = 1;
    FILE *f = fopen(catalog_path(), "r"); if (!f) return;
    char l[1024];
    while (napps < MAXAPPS && fgets(l, sizeof l, f)) {
        if (l[0] == '#' || l[0] == '\n') continue;
        char *nl = strpbrk(l, "\r\n"); if (nl) *nl = 0;
        char *c[10] = { 0 }; int n = 0; char *p = l;
        while (n < 10) { c[n++] = p; char *t = strchr(p, '\t'); if (!t) break; *t = 0; p = t + 1; }
        if (!pkg_valid_id(c[0])) continue;
        snprintf(app[napps].id, sizeof app[napps].id, "%s", c[0]);
        field(app[napps].name, sizeof app[napps].name, n > 1 ? c[1] : ""); if (!app[napps].name[0]) snprintf(app[napps].name, sizeof app[napps].name, "%s", c[0]);
        snprintf(app[napps].cat, sizeof app[napps].cat, "%s", n > 2 && strcmp(c[2], "-") ? c[2] : "Other");
        field(app[napps].desc, sizeof app[napps].desc, n > 3 ? c[3] : NULL); field(app[napps].ver, sizeof app[napps].ver, n > 4 ? c[4] : NULL);
        app[napps].size_mb = n > 5 && strcmp(c[5], "-") ? atoi(c[5]) : 0;
        field(app[napps].dev, sizeof app[napps].dev, n > 6 ? c[6] : NULL); field(app[napps].lic, sizeof app[napps].lic, n > 7 ? c[7] : NULL);
        field(app[napps].home, sizeof app[napps].home, n > 8 ? c[8] : NULL); field(app[napps].perms, sizeof app[napps].perms, n > 9 ? c[9] : NULL);
        napps++;
    }
    fclose(f);
}
static void refresh(void) {
    load(); for (int i = 0; i < napps; i++) app[i].installed = false;
    DIR *d = opendir(app_dir()); if (!d) return; struct dirent *de;
    while ((de = readdir(d))) for (int i = 0; i < napps; i++) if (!strcmp(de->d_name, app[i].id)) app[i].installed = true;
    closedir(d);
}
int host_store_count(void) { load(); return napps; }
const char *host_store_name(int i) { load(); return i >= 0 && i < napps ? app[i].name : ""; }
const char *host_store_category(int i) { load(); return i >= 0 && i < napps ? app[i].cat : ""; }
const char *host_store_desc(int i) { load(); return i >= 0 && i < napps ? app[i].desc : ""; }
/* 0 = not installed, 1 = installed, 2 = install/remove running */
const char *host_store_version(int i) { load(); return i >= 0 && i < napps ? app[i].ver : ""; }
int host_store_size_mb(int i) { load(); return i >= 0 && i < napps ? app[i].size_mb : 0; }
const char *host_store_developer(int i) { load(); return i >= 0 && i < napps ? app[i].dev : ""; }
const char *host_store_license(int i) { load(); return i >= 0 && i < napps ? app[i].lic : ""; }
const char *host_store_homepage(int i) { load(); return i >= 0 && i < napps ? app[i].home : ""; }
const char *host_store_id(int i) { load(); return i >= 0 && i < napps ? app[i].id : ""; }
/* comma separated Flatpak permission flags from the catalogue ("" = none listed); the UI turns them into plain words */
const char *host_store_permissions(int i) { load(); return i >= 0 && i < napps ? app[i].perms : ""; }
int host_store_state(int i) { refresh(); if (i < 0 || i >= napps) return 0; return (job.pid && job.idx == i) ? 2 : app[i].installed ? 1 : 0; }
void host_store_poll(void) {                                 /* call every frame: reap the install child, tell the user how it ended */
    if (!job.pid) return;
    int st; pid_t r = waitpid(job.pid, &st, WNOHANG);
    if (r != job.pid) return;
    int ok = WIFEXITED(st) && WEXITSTATUS(st) == 0; int i = job.idx; job.pid = 0; job.idx = -1; refresh();
    char msg[96]; snprintf(msg, sizeof msg, "%.90s", i >= 0 ? app[i].name : "App");
    if (ok) notify_post("App Store", job.removing ? "App removed" : "App installed", msg);
    else notify_post("App Store", job.removing ? "Remove failed" : "Install failed", "Check the network, then try again.");
}
/* remove an installed app through the same root helper ("saaros-pkg client remove <id>"); returns 0 = started, -1 = refused */
int host_store_remove(int i) {
    refresh(); if (i < 0 || i >= napps || !app[i].installed) return -1;
    if (job.pid) { notify_post("App Store", "Please wait", "Another job is still running."); return -1; }
    const char *cl = getenv("SAAROS_PKG_CLIENT"); if (!cl) cl = "/usr/local/sbin/saaros-pkg";
    pid_t p = fork(); if (p < 0) return -1;
    if (p == 0) { signal(SIGPIPE, SIG_DFL); execl(cl, cl, "client", "remove", app[i].id, (char *)NULL); _exit(127); }
    job.pid = p; job.idx = i; job.removing = true;
    char msg[96]; snprintf(msg, sizeof msg, "%.60s", app[i].name); notify_post("App Store", "Removing", msg);
    return 0;
}
/* click on a store item: open it if installed, else install. returns 1 = a window was started, 0 = install started, -1 = refused/failed */
int host_store_action(int i) {
    refresh(); if (i < 0 || i >= napps) return -1;
    if (job.pid) { notify_post("App Store", "Please wait", "Another install is still running."); return -1; }
    if (app[i].installed) {
        char what[112]; snprintf(what, sizeof what, "fp:%.100s", app[i].id);
        if (wlhost_launch(what) == 0) { notify_post(app[i].name, "Starting", "The window opens in a few seconds."); return 1; }
        notify_post("App Store", "Cannot start app", "The desktop could not open a window for it."); return -1;
    }
    const char *cl = getenv("SAAROS_PKG_CLIENT"); if (!cl) cl = "/usr/local/sbin/saaros-pkg";
    pid_t p = fork(); if (p < 0) return -1;
    if (p == 0) { signal(SIGPIPE, SIG_DFL); execl(cl, cl, "client", "install", app[i].id, (char *)NULL); _exit(127); }
    job.pid = p; job.idx = i; job.removing = false;
    char msg[96]; snprintf(msg, sizeof msg, "%.60s: downloading (needs network)", app[i].name); notify_post("App Store", "Installing", msg);
    return 0;
}

const uint32_t *host_store_icon(int i) {
    load(); load_icons(); if (!icon_blob || i < 0 || i >= napps) return NULL; size_t rec = 96 + ICON_PX * ICON_PX * 4;
    for (int k = 0; k < nicons; k++) { const unsigned char *r = icon_blob + rec * k; if (!strncmp((const char *)r, app[i].id, 96)) return (const uint32_t *)(r + 96); }
    return NULL;
}
