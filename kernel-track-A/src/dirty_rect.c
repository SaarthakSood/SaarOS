#include "dirty_rect.h"

#define DIRTY_CAPACITY DIRTY_MAX_RECTS
typedef uint64_t dirty_area_t;

static dirty_area_t rect_area(drect_t r) {
    if (r.w <= 0 || r.h <= 0) return 0;
    return (dirty_area_t)(uint32_t)r.w * (dirty_area_t)(uint32_t)r.h;
}
static drect_t rect_union(drect_t a, drect_t b) {
    int x1 = a.x < b.x ? a.x : b.x, y1 = a.y < b.y ? a.y : b.y;
    int64_t ax2 = (int64_t)a.x + a.w, ay2 = (int64_t)a.y + a.h, bx2 = (int64_t)b.x + b.w, by2 = (int64_t)b.y + b.h;
    int64_t x2 = ax2 > bx2 ? ax2 : bx2, y2 = ay2 > by2 ? ay2 : by2;
    drect_t r; r.x = x1; r.y = y1; r.w = (int)(x2 - x1); r.h = (int)(y2 - y1); return r;
}
static bool rect_touches(drect_t a, drect_t b) {
    int64_t ax2 = (int64_t)a.x + a.w, ay2 = (int64_t)a.y + a.h, bx2 = (int64_t)b.x + b.w, by2 = (int64_t)b.y + b.h;
    return (int64_t)a.x <= bx2 && (int64_t)b.x <= ax2 && (int64_t)a.y <= by2 && (int64_t)b.y <= ay2;
}
static dirty_area_t overlap_area(drect_t a, drect_t b) {
    int64_t x1 = a.x > b.x ? a.x : b.x, y1 = a.y > b.y ? a.y : b.y;
    int64_t ax2 = (int64_t)a.x + a.w, ay2 = (int64_t)a.y + a.h, bx2 = (int64_t)b.x + b.w, by2 = (int64_t)b.y + b.h;
    int64_t x2 = ax2 < bx2 ? ax2 : bx2, y2 = ay2 < by2 ? ay2 : by2;
    if (x2 <= x1 || y2 <= y1) return 0;
    return (dirty_area_t)(x2 - x1) * (dirty_area_t)(y2 - y1);
}
/* merge when the rectangles overlap or touch AND union area <= 1.25 x (area a + area b); no multiplication by 5 (no overflow) */
static bool merge_is_efficient(drect_t a, drect_t b) {
    dirty_area_t combined = rect_area(a) + rect_area(b), merged;
    if (!rect_touches(a, b)) return false;
    merged = rect_area(rect_union(a, b));
    if (merged <= combined) return true;
    return merged - combined <= combined / 4;
}
static bool clip_rect(int x, int y, int w, int h, int screen_w, int screen_h, drect_t *out) {
    int64_t x1, y1, x2, y2;
    if (out == NULL || screen_w <= 0 || screen_h <= 0 || w <= 0 || h <= 0) return false;
    x1 = x; y1 = y; x2 = x1 + (int64_t)w; y2 = y1 + (int64_t)h;
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 > screen_w) x2 = screen_w;
    if (y2 > screen_h) y2 = screen_h;
    if (x1 >= x2 || y1 >= y2) return false;
    out->x = (int)x1; out->y = (int)y1; out->w = (int)(x2 - x1); out->h = (int)(y2 - y1);
    return true;
}
/* exact union area of up to 16 rectangles: coordinate compression + sweep over X (256 bytes of stack) */
static dirty_area_t total_dirty_area(const dirty_t *d) {
    int xs[DIRTY_CAPACITY * 2], ys[DIRTY_CAPACITY * 2], nx = 0; dirty_area_t total = 0;
    for (int i = 0; i < d->n; i++) { const drect_t *r = &d->r[i]; if (r->w <= 0 || r->h <= 0) continue; xs[nx++] = r->x; xs[nx++] = r->x + r->w; }
    for (int i = 1; i < nx; i++) { int v = xs[i], j = i; while (j > 0 && xs[j - 1] > v) { xs[j] = xs[j - 1]; j--; } xs[j] = v; }
    for (int i = 0; i + 1 < nx; i++) {
        int x1 = xs[i], x2 = xs[i + 1], ny = 0; dirty_area_t covered_y = 0;
        if (x1 == x2) continue;
        for (int j = 0; j < d->n; j++) { const drect_t *r = &d->r[j]; if (r->w <= 0 || r->h <= 0) continue; if (r->x < x2 && r->x + r->w > x1) { ys[ny++] = r->y; ys[ny++] = r->y + r->h; } }
        for (int j = 1; j < ny; j++) { int v = ys[j], k = j; while (k > 0 && ys[k - 1] > v) { ys[k] = ys[k - 1]; k--; } ys[k] = v; }
        for (int j = 0; j + 1 < ny; j++) {
            int y1 = ys[j], y2 = ys[j + 1]; bool covered = false;
            if (y1 == y2) continue;
            for (int k = 0; k < d->n; k++) { const drect_t *r = &d->r[k]; if (r->w <= 0 || r->h <= 0) continue; if (r->x < x2 && r->x + r->w > x1 && r->y <= y1 && r->y + r->h >= y2) { covered = true; break; } }
            if (covered) covered_y += (dirty_area_t)(y2 - y1);
        }
        total += (dirty_area_t)(x2 - x1) * covered_y;
    }
    return total;
}
static void collapse_full_screen(dirty_t *d, int screen_w, int screen_h) { d->n = 1; d->r[0].x = 0; d->r[0].y = 0; d->r[0].w = screen_w; d->r[0].h = screen_h; }
static void merge_pair(dirty_t *d, int a, int b) { d->r[a] = rect_union(d->r[a], d->r[b]); for (int i = b; i + 1 < d->n; i++) d->r[i] = d->r[i + 1]; d->n--; }
static void merge_efficient(dirty_t *d) {
    bool changed = true;
    while (changed) { changed = false;
        for (int i = 0; i < d->n && !changed; i++) for (int j = i + 1; j < d->n; j++) if (merge_is_efficient(d->r[i], d->r[j])) { merge_pair(d, i, j); changed = true; break; } }
}
static void merge_least_waste(dirty_t *d) {
    int best_a = 0, best_b = 1; dirty_area_t best_waste = UINT64_MAX;
    for (int i = 0; i < d->n; i++) for (int j = i + 1; j < d->n; j++) {
        dirty_area_t combined = rect_area(d->r[i]) + rect_area(d->r[j]) - overlap_area(d->r[i], d->r[j]);
        dirty_area_t waste = rect_area(rect_union(d->r[i], d->r[j])) - combined;
        if (waste < best_waste) { best_waste = waste; best_a = i; best_b = j; }
    }
    merge_pair(d, best_a, best_b);
}

void dirty_clear(dirty_t *d) { if (d) d->n = 0; }

void dirty_add(dirty_t *d, int x, int y, int w, int h, int screen_w, int screen_h) {
    drect_t incoming;
    if (d == NULL) return;
    if (screen_w <= 0 || screen_h <= 0) { d->n = 0; return; }
    if (d->n < 0) d->n = 0;
    if (d->n > DIRTY_CAPACITY) d->n = DIRTY_CAPACITY;
    for (int i = 0; i < d->n;) {                       /* clip the existing damage to the current screen (it may have been resized) */
        drect_t c;
        if (!clip_rect(d->r[i].x, d->r[i].y, d->r[i].w, d->r[i].h, screen_w, screen_h, &c)) { for (int j = i; j + 1 < d->n; j++) d->r[j] = d->r[j + 1]; d->n--; continue; }
        d->r[i] = c; i++;
    }
    if (!clip_rect(x, y, w, h, screen_w, screen_h, &incoming)) return;
    for (int i = 0; i < d->n;) {                       /* merge the incoming rectangle wherever efficient; restart, the grown rectangle may touch an earlier one */
        if (merge_is_efficient(incoming, d->r[i])) { incoming = rect_union(incoming, d->r[i]); for (int j = i; j + 1 < d->n; j++) d->r[j] = d->r[j + 1]; d->n--; i = 0; continue; }
        i++;
    }
    if (d->n >= DIRTY_CAPACITY) merge_least_waste(d);  /* full: never drop damage, merge the pair that wastes the least */
    d->r[d->n++] = incoming;
    merge_efficient(d);
    {   dirty_area_t screen_area = (dirty_area_t)(uint32_t)screen_w * (dirty_area_t)(uint32_t)screen_h;
        dirty_area_t threshold = (screen_area / 4U) * 3U + ((screen_area % 4U) * 3U) / 4U;
        if (total_dirty_area(d) > threshold) collapse_full_screen(d, screen_w, screen_h); }
}

bool dirty_empty(const dirty_t *d) { return d == NULL || d->n <= 0; }
int dirty_count(const dirty_t *d) { if (d == NULL || d->n <= 0) return 0; return d->n > DIRTY_CAPACITY ? DIRTY_CAPACITY : d->n; }
drect_t dirty_get(const dirty_t *d, int i) { drect_t e = { 0, 0, 0, 0 }; if (d == NULL || i < 0 || i >= dirty_count(d)) return e; return d->r[i]; }
