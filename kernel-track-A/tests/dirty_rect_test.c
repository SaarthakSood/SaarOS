/* Host test for src/dirty_rect.c: gcc -Wall -Wextra -fsanitize=address,undefined -Iinclude -o /tmp/dirtyt tests/dirty_rect_test.c src/dirty_rect.c && /tmp/dirtyt */
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <limits.h>
#include "dirty_rect.h"

#define SCREEN_W 64
#define SCREEN_H 48
#define PIXELS (SCREEN_W * SCREEN_H)
#define FUZZ_ITERATIONS 100000

static uint8_t reference[PIXELS];
static uint32_t rng_state = 0xA5319E27U;
static uint32_t random_u32(void) { uint32_t x = rng_state; x ^= x << 13; x ^= x >> 17; x ^= x << 5; rng_state = x; return x; }
static int random_range(int min, int max) { return min + (int)(random_u32() % (uint32_t)(max - min + 1)); }

static void mark_reference(int x, int y, int w, int h) {
    int64_t x1 = x, y1 = y, x2 = x1 + (int64_t)w, y2 = y1 + (int64_t)h;
    if (w <= 0 || h <= 0) return;
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 > SCREEN_W) x2 = SCREEN_W;
    if (y2 > SCREEN_H) y2 = SCREEN_H;
    for (int py = (int)y1; py < (int)y2; py++) for (int px = (int)x1; px < (int)x2; px++) reference[py * SCREEN_W + px] = 1;
}
static bool covered_by_dirty(const dirty_t *d, int x, int y) {
    for (int i = 0; i < dirty_count(d); i++) { drect_t r = dirty_get(d, i); if (x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h) return true; }
    return false;
}
static bool validate(const dirty_t *d, int iteration) {
    int count = dirty_count(d);
    if (count < 0 || count > DIRTY_MAX_RECTS) { printf("[FAIL] Rectangle count at iteration %d\n", iteration); return false; }
    for (int i = 0; i < count; i++) {
        drect_t r = dirty_get(d, i);
        if (r.x < 0 || r.y < 0 || r.w <= 0 || r.h <= 0 || (int64_t)r.x + r.w > SCREEN_W || (int64_t)r.y + r.h > SCREEN_H) { printf("[FAIL] Out-of-screen rectangle at %d\n", iteration); return false; }
    }
    for (int y = 0; y < SCREEN_H; y++) for (int x = 0; x < SCREEN_W; x++)
        if (reference[y * SCREEN_W + x] && !covered_by_dirty(d, x, y)) { printf("[FAIL] Lost damage at iteration %d: (%d,%d)\n", iteration, x, y); return false; }
    return true;
}

static int test_empty(void) { dirty_t d; dirty_clear(&d); if (!dirty_empty(&d) || dirty_count(&d) != 0) return 1; printf("[PASS] Empty set and clear\n"); return 0; }
static int test_clipping(void) {
    dirty_t d; dirty_clear(&d);
    dirty_add(&d, -10, -10, 20, 20, SCREEN_W, SCREEN_H);
    if (dirty_count(&d) != 1) return 1;
    drect_t r = dirty_get(&d, 0);
    if (r.x != 0 || r.y != 0 || r.w != 10 || r.h != 10) return 1;
    dirty_add(&d, 0, 0, 0, 20, SCREEN_W, SCREEN_H); dirty_add(&d, 0, 0, 20, -1, SCREEN_W, SCREEN_H);
    if (dirty_count(&d) != 1) return 1;
    printf("[PASS] Clipping and invalid dimensions\n"); return 0;
}
static int test_merge(void) {
    dirty_t d; dirty_clear(&d);
    dirty_add(&d, 2, 2, 10, 10, SCREEN_W, SCREEN_H); dirty_add(&d, 6, 6, 10, 10, SCREEN_W, SCREEN_H);   /* union 14x14 = 196 <= 1.25 * 200 */
    if (dirty_count(&d) != 1) return 1;
    drect_t r = dirty_get(&d, 0);
    if (r.x != 2 || r.y != 2 || r.w != 14 || r.h != 14) return 1;
    dirty_clear(&d);
    dirty_add(&d, 2, 2, 10, 10, SCREEN_W, SCREEN_H); dirty_add(&d, 8, 8, 10, 10, SCREEN_W, SCREEN_H);   /* union 16x16 = 256 > 250: must stay two rectangles */
    if (dirty_count(&d) != 2) return 1;
    printf("[PASS] Merge rule (1.25 x area)\n"); return 0;
}
static int test_far_apart_not_merged(void) {
    dirty_t d; dirty_clear(&d);
    dirty_add(&d, 0, 0, 4, 4, SCREEN_W, SCREEN_H); dirty_add(&d, 50, 40, 4, 4, SCREEN_W, SCREEN_H);
    if (dirty_count(&d) != 2) return 1;
    printf("[PASS] Distant rectangles stay separate\n"); return 0;
}
static int test_full_screen_collapse(void) {
    dirty_t d; dirty_clear(&d);
    dirty_add(&d, 0, 0, 64, 48, 64, 48);
    if (dirty_count(&d) != 1) return 1;
    drect_t r = dirty_get(&d, 0);
    if (r.x != 0 || r.y != 0 || r.w != 64 || r.h != 48) return 1;
    printf("[PASS] Full-screen collapse\n"); return 0;
}
static int test_threshold_collapse(void) {
    dirty_t d; dirty_clear(&d);
    dirty_add(&d, 0, 0, 64, 38, SCREEN_W, SCREEN_H);          /* 2432 / 3072 = 79 % > 75 % */
    drect_t r = dirty_get(&d, 0);
    if (dirty_count(&d) != 1 || r.w != SCREEN_W || r.h != SCREEN_H) return 1;
    dirty_clear(&d);
    dirty_add(&d, 0, 0, 64, 30, SCREEN_W, SCREEN_H);          /* 62 % stays as is */
    r = dirty_get(&d, 0);
    if (dirty_count(&d) != 1 || r.h != 30) return 1;
    printf("[PASS] 75%% threshold collapse\n"); return 0;
}
static int test_overflow_inputs(void) {
    dirty_t d; dirty_clear(&d);
    dirty_add(&d, INT_MAX, INT_MAX, INT_MAX, INT_MAX, SCREEN_W, SCREEN_H);
    dirty_add(&d, INT_MIN, INT_MIN, INT_MAX, INT_MAX, SCREEN_W, SCREEN_H);
    dirty_add(&d, 0, 0, INT_MAX, INT_MAX, SCREEN_W, SCREEN_H);
    for (int i = 0; i < dirty_count(&d); i++) { drect_t r = dirty_get(&d, i); if (r.x < 0 || r.y < 0 || (int64_t)r.x + r.w > SCREEN_W || (int64_t)r.y + r.h > SCREEN_H) return 1; }
    printf("[PASS] Extreme integer inputs\n"); return 0;
}
static int test_capacity(void) {
    dirty_t d; dirty_clear(&d); memset(reference, 0, sizeof reference);
    for (int i = 0; i < 17; i++) { int x = (i % 6) * 10, y = (i / 6) * 10; dirty_add(&d, x, y, 3, 3, SCREEN_W, SCREEN_H); mark_reference(x, y, 3, 3); }
    if (dirty_count(&d) != 16) return 1;
    if (!validate(&d, -1)) return 1;
    printf("[PASS] Full capacity and least-waste merging\n"); return 0;
}
static int test_null_and_bad_screen(void) {
    dirty_t d; dirty_clear(&d); dirty_add(NULL, 0, 0, 1, 1, 10, 10); dirty_clear(NULL);
    if (!dirty_empty(NULL) || dirty_count(NULL) != 0) return 1;
    dirty_add(&d, 0, 0, 5, 5, 0, 10); if (dirty_count(&d) != 0) return 1;
    d.n = 99; if (dirty_count(&d) != DIRTY_MAX_RECTS) return 1; d.n = -5; if (dirty_count(&d) != 0) return 1;
    drect_t e = dirty_get(&d, 3); if (e.w != 0 || e.h != 0) return 1;
    printf("[PASS] NULL, bad screen size, corrupt count\n"); return 0;
}
static int test_random_fuzz(void) {
    dirty_t d; dirty_clear(&d); memset(reference, 0, sizeof reference);
    for (int i = 0; i < FUZZ_ITERATIONS; i++) {
        int x = random_range(-80, 100), y = random_range(-80, 100), w = random_range(-10, 100), h = random_range(-10, 100);
        if (random_u32() % 40 == 0) { dirty_clear(&d); memset(reference, 0, sizeof reference); }   /* new frame */
        mark_reference(x, y, w, h);
        dirty_add(&d, x, y, w, h, SCREEN_W, SCREEN_H);
        if (!validate(&d, i)) return 1;
    }
    printf("[PASS] %d randomized damage operations\n", FUZZ_ITERATIONS); return 0;
}
static int test_small_rect_fuzz(void) {          /* many small rectangles: this is where the 16-slot limit is stressed */
    dirty_t d; dirty_clear(&d); memset(reference, 0, sizeof reference);
    for (int i = 0; i < FUZZ_ITERATIONS; i++) {
        int x = random_range(0, 63), y = random_range(0, 47), w = random_range(1, 5), h = random_range(1, 5);
        if (random_u32() % 60 == 0) { dirty_clear(&d); memset(reference, 0, sizeof reference); }
        mark_reference(x, y, w, h); dirty_add(&d, x, y, w, h, SCREEN_W, SCREEN_H);
        if (!validate(&d, i)) return 1;
    }
    printf("[PASS] %d small-rectangle operations\n", FUZZ_ITERATIONS); return 0;
}

int main(void) {
    int failures = 0;
    failures += test_empty(); failures += test_clipping(); failures += test_merge(); failures += test_far_apart_not_merged();
    failures += test_full_screen_collapse(); failures += test_threshold_collapse(); failures += test_overflow_inputs();
    failures += test_capacity(); failures += test_null_and_bad_screen(); failures += test_random_fuzz(); failures += test_small_rect_fuzz();
    printf("dirty rect test: %d failure(s)\n", failures);
    return failures ? 1 : 0;
}
