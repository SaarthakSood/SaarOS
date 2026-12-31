#include "system.h"

/* Notification service: a bounded history (newest first). Apps post through SYS_NOTIFY, the kernel posts its own events.
 * The desktop (panels.c) only reads; it owns no notification state. */
bool notify_dismiss(int i);
static notif_t q[NOTIF_MAX];
static int n;
static uint32_t seq;

static void cpy(char *d, size_t cap, const char *s) { size_t i = 0; for (; s && s[i] && i + 1 < cap; i++) d[i] = s[i]; d[i] = 0; }

/* Anti-spam (v20): an app cannot flood the screen or the history.
 *  - at most LIM_BURST notifications per LIM_WINDOW_S seconds per app (the kernel's own "System" messages are not rate-limited)
 *  - an identical title+body from the same app within DUP_WINDOW_S seconds is dropped
 *  - one app can hold at most PER_APP_MAX entries in the history, so it cannot push everybody else's notifications out
 * Dropped posts are counted (notify_dropped). notify_set_limits(false) is for the self-test only. */
#define LIM_APPS 8
#define LIM_BURST 3
#define LIM_WINDOW_S 10
#define DUP_WINDOW_S 30
#define PER_APP_MAX 5
static struct { char app[16]; uint32_t t[LIM_BURST]; uint8_t cnt; } lim[LIM_APPS];
static bool limits_on = true;
static uint32_t dropped;
void notify_set_limits(bool on) { limits_on = on; }
uint32_t notify_dropped(void) { return dropped; }

static bool rate_allow(const char *app, uint32_t now, uint32_t hz) {
    uint32_t window = LIM_WINDOW_S * (hz ? hz : 100); int slot = -1, oldest = 0; uint32_t oldest_age = 0;
    for (int i = 0; i < LIM_APPS; i++) if (lim[i].app[0] && !strncmp(lim[i].app, app, sizeof lim[i].app - 1)) { slot = i; break; }
    if (slot < 0) {
        for (int i = 0; i < LIM_APPS; i++) if (!lim[i].app[0]) { slot = i; break; }
        if (slot < 0) {                                           /* table full: reuse the app that has been quiet the longest */
            for (int i = 0; i < LIM_APPS; i++) { uint32_t age = lim[i].cnt ? now - lim[i].t[lim[i].cnt - 1] : 0xFFFFFFFFu; if (age >= oldest_age) { oldest_age = age; oldest = i; } }
            slot = oldest;
        }
        memset(&lim[slot], 0, sizeof lim[slot]); cpy(lim[slot].app, sizeof lim[slot].app, app);
    }
    int keep = 0;
    for (int i = 0; i < lim[slot].cnt; i++) if (now - lim[slot].t[i] < window) lim[slot].t[keep++] = lim[slot].t[i];   /* forget stamps older than the window */
    lim[slot].cnt = (uint8_t)keep;
    if (lim[slot].cnt >= LIM_BURST) return false;
    lim[slot].t[lim[slot].cnt++] = now; return true;
}

void notify_post(const char *app, const char *title, const char *body) {
    if (!app) app = "";
    if (!title) title = "";
    if (!body) body = "";
    uint32_t now = timer_ticks(), hz = timer_hz(); if (!hz) hz = 100;
    if (limits_on) {
        for (int i = 0; i < n; i++)
            if (!strncmp(q[i].app, app, sizeof q[i].app - 1) && !strncmp(q[i].title, title, sizeof q[i].title - 1) && !strncmp(q[i].body, body, sizeof q[i].body - 1) && now - q[i].tick < DUP_WINDOW_S * hz) { dropped++; return; }
        if (strcmp(app, "System") && !rate_allow(app, now, hz)) { dropped++; return; }
        int mine = 0, last = -1;
        for (int i = 0; i < n; i++) if (!strncmp(q[i].app, app, sizeof q[i].app - 1)) { mine++; last = i; }
        if (mine >= PER_APP_MAX && last >= 0) notify_dismiss(last);    /* this app's oldest entry makes room */
    }
    if (n == NOTIF_MAX) n--;                                 /* oldest falls off */
    memmove(&q[1], &q[0], (size_t)n * sizeof(notif_t));
    memset(&q[0], 0, sizeof q[0]);
    cpy(q[0].app, sizeof q[0].app, app); cpy(q[0].title, sizeof q[0].title, title); cpy(q[0].body, sizeof q[0].body, body);
    clock_t_ c;
    if (clock_now(&c)) q[0].when = (uint32_t)c.m | (uint32_t)c.h << 6 | (uint32_t)c.d << 11 | (uint32_t)c.mo << 16 | (uint32_t)(c.y - 2000) << 20;
    q[0].tick = now; q[0].seq = ++seq; q[0].read = false;
    n++;
}
int notify_count(void) { return n; }
bool notify_get(int i, notif_t *out) { if (i < 0 || i >= n) return false; *out = q[i]; return true; }
bool notify_dismiss(int i) { if (i < 0 || i >= n) return false; memmove(&q[i], &q[i + 1], (size_t)(n - i - 1) * sizeof(notif_t)); n--; return true; }
void notify_clear(void) { n = 0; }
int notify_unread(void) { int u = 0; for (int i = 0; i < n; i++) if (!q[i].read) u++; return u; }
void notify_mark_all_read(void) { for (int i = 0; i < n; i++) q[i].read = true; }
uint32_t notify_last_seq(void) { return seq; }
