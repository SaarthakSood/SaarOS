#ifndef SAAROS_LAUNCHER_SEARCH_H
#define SAAROS_LAUNCHER_SEARCH_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

/* Fixed capacities keep the search engine allocation-free (suitable for
 * Track A freestanding x86_64 kernel and low-end Track B hardware). */
#define LSEARCH_MAX_APPS      64
#define LSEARCH_MAX_RESULTS   64
#define LSEARCH_MAX_RECENT    16
#define LSEARCH_DEFAULT_RECENT 5
#define LSEARCH_QUERY_CAP     64

typedef struct {
    const char *id;        /* unique stable app identifier */
    const char *name;      /* display name */
    const char *keywords;  /* space-separated optional keywords (may be NULL) */
    bool pinned;           /* shown in empty-query pinned list */
    int kind;              /* launcher dispatch kind (0 app, 1 win, 4 panel, etc.) */
    int arg;               /* launcher dispatch argument */
} lsearch_app_t;

typedef enum {
    LSEARCH_RENDER_EMPTY_QUERY = 0,
    LSEARCH_RENDER_NO_RESULTS  = 1,
    LSEARCH_RENDER_RESULTS     = 2
} lsearch_render_state_t;

typedef enum {
    LSEARCH_NAV_UP = 0,
    LSEARCH_NAV_DOWN,
    LSEARCH_NAV_HOME,
    LSEARCH_NAV_END,
    LSEARCH_NAV_ENTER,
    LSEARCH_NAV_ESCAPE
} lsearch_nav_key_t;

typedef enum {
    LSEARCH_ACT_NONE = 0,
    LSEARCH_ACT_CLOSE,
    LSEARCH_ACT_LAUNCH
} lsearch_action_kind_t;

typedef struct {
    lsearch_action_kind_t kind;
    const char *app_id;    /* valid when kind == LSEARCH_ACT_LAUNCH */
    int app_index;         /* index into apps array, or -1 */
} lsearch_action_t;

typedef struct {
    const lsearch_app_t *pinned[LSEARCH_MAX_APPS];
    size_t pinned_count;
    const lsearch_app_t *recent[LSEARCH_MAX_RECENT];
    size_t recent_count;
} lsearch_empty_data_t;

typedef struct {
    int app_index;
    int score;
} lsearch_hit_t;

typedef struct {
    const lsearch_app_t *apps;
    size_t app_count;
    char raw_query[LSEARCH_QUERY_CAP];
    char norm_query[LSEARCH_QUERY_CAP];
    lsearch_hit_t results[LSEARCH_MAX_RESULTS];
    size_t result_count;
    size_t selected;
    const char *recent_ids[LSEARCH_MAX_RECENT];
    size_t recent_count;
    size_t max_recent;
} lsearch_state_t;

/* Normalize text for case-insensitive, whitespace-tolerant matching.
 * Collapses runs of whitespace (' ', '\t', '\n', '\r', '\v', '\f', and UTF-8
 * NBSP U+00A0 = 0xC2 0xA0) to a single ASCII space, trims leading/trailing
 * whitespace, and lowercases ASCII letters ('A'..'Z' -> 'a'..'z').
 * This is simple per-character ASCII lowercasing, not full Unicode case
 * folding ("ß" does not expand to "ss"). */
size_t lsearch_normalize(const char *s, char *out, size_t out_cap);

/* Initialize state over a caller-owned array of apps. */
void lsearch_init(lsearch_state_t *st, const lsearch_app_t *apps, size_t app_count);

/* Update maximum recent entries tracked (clamped to LSEARCH_MAX_RECENT).
 * Truncates existing recent list if it exceeds the new limit. */
void lsearch_set_max_recent(lsearch_state_t *st, size_t max_recent);

/* Record an app launch in recent history.
 * No-op if max_recent == 0 or id is NULL or not present in apps.
 * Moves existing id to front without duplicates and enforces max_recent. */
void lsearch_note_recent(lsearch_state_t *st, const char *id);

/* Set the raw query string, preserving it for display while filtering/ranking
 * against its normalized form. Resets selected index to 0. */
void lsearch_set_query(lsearch_state_t *st, const char *raw_query);

const char *lsearch_query(const lsearch_state_t *st);
const char *lsearch_norm_query(const lsearch_state_t *st);
bool lsearch_is_empty_query(const lsearch_state_t *st);
lsearch_render_state_t lsearch_render_state(const lsearch_state_t *st);

size_t lsearch_result_count(const lsearch_state_t *st);
const lsearch_app_t *lsearch_result_at(const lsearch_state_t *st, size_t idx);
size_t lsearch_selected_index(const lsearch_state_t *st);

/* Set selected index. Out-of-range index is a no-op. */
void lsearch_set_selected(lsearch_state_t *st, size_t idx);

/* Handle navigation keys (Up, Down, Home, End, Enter, Escape). */
lsearch_action_t lsearch_handle_nav(lsearch_state_t *st, lsearch_nav_key_t key);

/* Populate pinned and recent lists for empty-query rendering without heap
 * allocation (no HashSet). Deterministic with duplicate IDs (first match). */
void lsearch_empty_query_data(const lsearch_state_t *st, lsearch_empty_data_t *out);
size_t lsearch_recent_count(const lsearch_state_t *st);
const char *lsearch_recent_id_at(const lsearch_state_t *st, size_t idx);

#endif /* SAAROS_LAUNCHER_SEARCH_H */
