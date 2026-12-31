#include "launcher_search.h"

/* Freestanding string helpers so this module compiles identically on
 * Track A (bare-metal x86_64) and Track B (hosted Linux). */
static size_t ls_strlen(const char *s) {
    size_t n = 0;
    if (!s) return 0;
    while (s[n]) n++;
    return n;
}

static bool ls_streq(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        if (*a != *b) return false;
        a++;
        b++;
    }
    return *a == *b;
}

static char ls_ascii_lower(unsigned char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : (char)c;
}

/* Returns byte length consumed if s points at whitespace, else 0.
 * Recognizes ASCII whitespace plus UTF-8 NBSP (U+00A0 = 0xC2 0xA0). */
static size_t ls_ws_len(const unsigned char *s) {
    unsigned char c = s[0];
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f')
        return 1;
    if (c == 0xC2 && s[1] == 0xA0)
        return 2;
    return 0;
}

static void ls_copy_raw(char *dst, size_t cap, const char *src) {
    size_t i = 0;
    if (!cap) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    while (src[i] && i + 1 < cap) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

/// Normalize text for case-insensitive, whitespace-tolerant matching.
/// Collapses runs of whitespace to a single ASCII space, trims
/// leading/trailing whitespace, and lowercases ASCII characters.
/// This is simple per-character ASCII lowercasing, not full Unicode
/// case folding ("ß" does not expand to "ss").
size_t lsearch_normalize(const char *s, char *out, size_t out_cap) {
    size_t w = 0;
    bool prev_space = true;
    const unsigned char *p = (const unsigned char *)s;

    if (!out || out_cap == 0) return 0;
    if (!p) {
        out[0] = '\0';
        return 0;
    }

    while (*p && w + 1 < out_cap) {
        size_t ws = ls_ws_len(p);
        if (ws > 0) {
            if (!prev_space) {
                out[w++] = ' ';
                prev_space = true;
            }
            p += ws;
        } else {
            out[w++] = ls_ascii_lower(*p);
            prev_space = false;
            p++;
        }
    }
    if (w > 0 && out[w - 1] == ' ') {
        w--;
    }
    out[w] = '\0';
    return w;
}

/* Substring search returning first match index or -1. */
static int ls_find_sub(const char *hay, const char *needle) {
    size_t hl = ls_strlen(hay);
    size_t nl = ls_strlen(needle);
    if (nl == 0) return 0;
    if (nl > hl) return -1;
    for (size_t i = 0; i + nl <= hl; i++) {
        size_t j = 0;
        while (j < nl && hay[i + j] == needle[j]) j++;
        if (j == nl) return (int)i;
    }
    return -1;
}

/* Score an app against an already-normalized non-empty query.
 * Higher score ranks earlier. 0 means no match. */
static int ls_score_app(const lsearch_app_t *app, const char *nq) {
    char nname[LSEARCH_QUERY_CAP];
    char nkw[LSEARCH_QUERY_CAP];
    size_t qlen = ls_strlen(nq);
    size_t namelen;
    int pos;

    if (!app || !nq || qlen == 0) return 0;

    namelen = lsearch_normalize(app->name, nname, sizeof(nname));
    if (ls_streq(nname, nq)) {
        return 100; /* exact name match */
    }
    pos = ls_find_sub(nname, nq);
    if (pos == 0 && namelen > qlen) {
        return 80; /* name prefix match */
    }
    if (pos > 0) {
        if (nname[pos - 1] == ' ') {
            return 60; /* word-start match in name */
        }
        return 40; /* substring match in name */
    }

    if (app->keywords && app->keywords[0]) {
        lsearch_normalize(app->keywords, nkw, sizeof(nkw));
        if (ls_streq(nkw, nq)) {
            return 35; /* exact keywords match */
        }
        pos = ls_find_sub(nkw, nq);
        if (pos == 0 || (pos > 0 && nkw[pos - 1] == ' ')) {
            return 30; /* keyword prefix / word-start match */
        }
        if (pos > 0) {
            return 20; /* keyword substring match */
        }
    }
    return 0;
}

static void ls_rebuild(lsearch_state_t *st) {
    st->result_count = 0;
    if (st->norm_query[0] == '\0') {
        st->selected = 0;
        return;
    }

    for (size_t i = 0; i < st->app_count && st->result_count < LSEARCH_MAX_RESULTS; i++) {
        int score = ls_score_app(&st->apps[i], st->norm_query);
        if (score > 0) {
            /* Insertion sort preserves original order on equal scores. */
            size_t pos = st->result_count++;
            while (pos > 0 && st->results[pos - 1].score < score) {
                st->results[pos] = st->results[pos - 1];
                pos--;
            }
            st->results[pos].app_index = (int)i;
            st->results[pos].score = score;
        }
    }
    st->selected = 0;
}

void lsearch_init(lsearch_state_t *st, const lsearch_app_t *apps, size_t app_count) {
    if (!st) return;
    st->apps = apps;
    st->app_count = app_count;
    st->raw_query[0] = '\0';
    st->norm_query[0] = '\0';
    st->result_count = 0;
    st->selected = 0;
    st->recent_count = 0;
    st->max_recent = LSEARCH_DEFAULT_RECENT;
    for (size_t i = 0; i < LSEARCH_MAX_RECENT; i++) {
        st->recent_ids[i] = NULL;
    }
}

void lsearch_set_max_recent(lsearch_state_t *st, size_t max_recent) {
    if (!st) return;
    if (max_recent > LSEARCH_MAX_RECENT) {
        max_recent = LSEARCH_MAX_RECENT;
    }
    st->max_recent = max_recent;
    if (st->recent_count > max_recent) {
        st->recent_count = max_recent;
    }
}

static const lsearch_app_t *ls_find_app_by_id(const lsearch_state_t *st, const char *id, size_t *out_idx) {
    if (!st || !id || !st->apps) return NULL;
    for (size_t i = 0; i < st->app_count; i++) {
        if (st->apps[i].id && ls_streq(st->apps[i].id, id)) {
            if (out_idx) *out_idx = i;
            return &st->apps[i];
        }
    }
    return NULL;
}

void lsearch_note_recent(lsearch_state_t *st, const char *id) {
    const lsearch_app_t *app;
    size_t keep = 0;

    if (!st || !id || st->max_recent == 0) {
        return;
    }
    /* Ignore unknown app IDs; store canonical pointer from apps array. */
    app = ls_find_app_by_id(st, id, NULL);
    if (!app) {
        return;
    }

    /* Remove any existing occurrence (retain). */
    for (size_t i = 0; i < st->recent_count; i++) {
        if (st->recent_ids[i] && !ls_streq(st->recent_ids[i], app->id)) {
            st->recent_ids[keep++] = st->recent_ids[i];
        }
    }
    st->recent_count = keep;

    /* Insert at front, truncating to max_recent if needed. */
    if (st->recent_count == st->max_recent) {
        st->recent_count--;
    }
    for (size_t i = st->recent_count; i > 0; i--) {
        st->recent_ids[i] = st->recent_ids[i - 1];
    }
    st->recent_ids[0] = app->id;
    st->recent_count++;
}

void lsearch_set_query(lsearch_state_t *st, const char *raw_query) {
    if (!st) return;
    ls_copy_raw(st->raw_query, sizeof(st->raw_query), raw_query);
    lsearch_normalize(st->raw_query, st->norm_query, sizeof(st->norm_query));
    ls_rebuild(st);
}

const char *lsearch_query(const lsearch_state_t *st) {
    return st ? st->raw_query : "";
}

const char *lsearch_norm_query(const lsearch_state_t *st) {
    return st ? st->norm_query : "";
}

bool lsearch_is_empty_query(const lsearch_state_t *st) {
    return !st || st->norm_query[0] == '\0';
}

lsearch_render_state_t lsearch_render_state(const lsearch_state_t *st) {
    if (!st || st->norm_query[0] == '\0') {
        return LSEARCH_RENDER_EMPTY_QUERY;
    }
    return st->result_count > 0 ? LSEARCH_RENDER_RESULTS : LSEARCH_RENDER_NO_RESULTS;
}

size_t lsearch_result_count(const lsearch_state_t *st) {
    return st ? st->result_count : 0;
}

const lsearch_app_t *lsearch_result_at(const lsearch_state_t *st, size_t idx) {
    if (!st || idx >= st->result_count) return NULL;
    return &st->apps[st->results[idx].app_index];
}

size_t lsearch_selected_index(const lsearch_state_t *st) {
    return st ? st->selected : 0;
}

void lsearch_set_selected(lsearch_state_t *st, size_t idx) {
    if (!st) return;
    if (idx < st->result_count) {
        st->selected = idx;
    }
}

lsearch_action_t lsearch_handle_nav(lsearch_state_t *st, lsearch_nav_key_t key) {
    lsearch_action_t act = { LSEARCH_ACT_NONE, NULL, -1 };
    if (!st) return act;

    switch (key) {
        case LSEARCH_NAV_UP:
            if (st->selected > 0) st->selected--;
            break;
        case LSEARCH_NAV_DOWN:
            if (st->result_count > 0 && st->selected + 1 < st->result_count) st->selected++;
            break;
        case LSEARCH_NAV_HOME:
            st->selected = 0;
            break;
        case LSEARCH_NAV_END:
            if (st->result_count > 0) st->selected = st->result_count - 1;
            break;
        case LSEARCH_NAV_ENTER:
            if (st->result_count > 0 && st->selected < st->result_count) {
                int ai = st->results[st->selected].app_index;
                act.kind = LSEARCH_ACT_LAUNCH;
                act.app_id = st->apps[ai].id;
                act.app_index = ai;
            }
            break;
        case LSEARCH_NAV_ESCAPE:
            act.kind = LSEARCH_ACT_CLOSE;
            break;
    }
    return act;
}

/* Populate pinned and recent lists without any HashSet or heap allocation.
 * Uses direct linear scan; deterministic with duplicate IDs (first match). */
void lsearch_empty_query_data(const lsearch_state_t *st, lsearch_empty_data_t *out) {
    if (!out) return;
    out->pinned_count = 0;
    out->recent_count = 0;
    if (!st || !st->apps) return;

    for (size_t i = 0; i < st->app_count && out->pinned_count < LSEARCH_MAX_APPS; i++) {
        if (st->apps[i].pinned) {
            out->pinned[out->pinned_count++] = &st->apps[i];
        }
    }

    for (size_t i = 0; i < st->recent_count && out->recent_count < LSEARCH_MAX_RECENT; i++) {
        const lsearch_app_t *found = ls_find_app_by_id(st, st->recent_ids[i], NULL);
        if (found) {
            out->recent[out->recent_count++] = found;
        }
    }
}

size_t lsearch_recent_count(const lsearch_state_t *st) {
    return st ? st->recent_count : 0;
}

const char *lsearch_recent_id_at(const lsearch_state_t *st, size_t idx) {
    if (!st || idx >= st->recent_count) return NULL;
    return st->recent_ids[idx];
}
