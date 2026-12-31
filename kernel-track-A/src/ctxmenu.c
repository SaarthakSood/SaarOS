#include "kernel.h"
#include "ctxmenu.h"

#define STAT_MAX 24
typedef struct { const char *id; uint32_t uses, last; uint8_t pin; } stat_t;   /* pin: 0 = no, else 1-based pin order */
static stat_t stats[STAT_MAX];
static int nstats;
static uint8_t pin_seq;

static stat_t *stat_find(const char *id, bool create) {
    for (int i = 0; i < nstats; i++) if (!strcmp(stats[i].id, id)) return &stats[i];
    if (!create || nstats >= STAT_MAX) return NULL;
    stats[nstats].id = id; stats[nstats].uses = stats[nstats].last = 0; stats[nstats].pin = 0;
    return &stats[nstats++];
}

void ctxmenu_reset(void) { nstats = 0; pin_seq = 0; }

void ctxmenu_record_use(const char *id, uint32_t now_ticks) {
    stat_t *s = stat_find(id, true);
    if (!s) return;
    if (s->uses < 0xFFFFFFFFu) s->uses++;
    s->last = now_ticks;
}

bool ctxmenu_pin(const char *id, bool pinned) {
    stat_t *s = stat_find(id, true);
    if (!s) return false;
    if (pinned && !s->pin) s->pin = ++pin_seq;
    if (!pinned) s->pin = 0;
    return true;
}

/* true if tbl[a] must come before tbl[b] */
static bool before(const ctx_action_t *tbl, int a, int b) {
    const stat_t *sa = stat_find(tbl[a].id, false), *sb = stat_find(tbl[b].id, false);
    unsigned pa = sa && sa->pin ? sa->pin : 0, pb = sb && sb->pin ? sb->pin : 0;
    if (pa != pb) return pa && (!pb || pa < pb);
    uint32_t ua = sa ? sa->uses : 0, ub = sb ? sb->uses : 0;
    if (ua != ub) return ua > ub;
    uint32_t la = sa ? sa->last : 0, lb = sb ? sb->last : 0;
    if (la != lb) return la > lb;
    return a < b;
}

int ctxmenu_build(const ctx_action_t *tbl, int n, uint32_t target, int *out, int max) {
    if (!tbl || !out || max <= 0) return 0;
    if (max > CTX_MAX_ITEMS) max = CTX_MAX_ITEMS;
    int cnt = 0;
    for (int i = 0; i < n && cnt < max; i++) {
        if (!(tbl[i].targets & target)) continue;
        if (tbl[i].enabled && !tbl[i].enabled()) continue;
        int j = cnt++;                                   /* insertion sort: stable and tiny (<= 12 items) */
        while (j > 0 && before(tbl, i, out[j - 1])) { out[j] = out[j - 1]; j--; }
        out[j] = i;
    }
    return cnt;
}
