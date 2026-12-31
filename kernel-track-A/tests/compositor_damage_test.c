#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include "kernel.h"

static int fails = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { printf("[FAIL] %s\n", msg); fails++; } \
    else { printf("[PASS] %s\n", msg); } \
} while (0)

/* Minimal hosted shims required by gfx.c */
#define TEST_W 800
#define TEST_H 600
static uint32_t g_lfb[TEST_W * TEST_H];
static uint32_t g_back[TEST_W * TEST_H];
static int g_presents = 0;
const uint8_t font_data[1] = {0};

uint32_t *host_fb_map(uint32_t *w, uint32_t *h) {
    *w = TEST_W; *h = TEST_H; return g_lfb;
}
void host_present(void) { g_presents++; }
void *kmalloc(size_t n) { return calloc(1, n); }
void  kfree(void *p) { free(p); }
void  kprintf(const char *fmt, ...) { (void)fmt; }
uint64_t perf_tsc(void) { return 0; }
void  perf_add(int id, uint64_t c) { (void)id; (void)c; }

static void paint_rect(uint32_t *buf, int x, int y, int w, int h, uint32_t col) {
    for (int yy = y; yy < y + h; yy++) {
        if (yy < 0 || yy >= TEST_H) continue;
        for (int xx = x; xx < x + w; xx++) {
            if (xx < 0 || xx >= TEST_W) continue;
            buf[yy * TEST_W + xx] = col;
        }
    }
}

static void sync_back_to_gfx(void) {
    gfx_copy_to_back(g_back);
}

int main(void) {
    CHECK(gfx_init_best(), "gfx_init_best in hosted damage test");
    memset(g_lfb, 0, sizeof g_lfb);
    memset(g_back, 0, sizeof g_back);
    sync_back_to_gfx();
    gfx_flip();
    g_presents = 0;

    /* 1. Empty dirty set does nothing */
    dirty_t d;
    dirty_clear(&d);
    gfx_flip_dirty(&d);
    CHECK(g_presents == 0, "empty dirty set performs zero presents");

    /* 2. Single cursor-sized rect */
    paint_rect(g_back, 120, 90, 24, 28, 0x00FF5500u);
    sync_back_to_gfx();
    dirty_add(&d, 120, 90, 24, 28, TEST_W, TEST_H);
    gfx_flip_dirty(&d);
    CHECK(g_presents == 1 && memcmp(g_lfb, g_back, sizeof g_lfb) == 0,
          "single dirty rect updates lfb pixel-identically");

    /* 3. Disjoint + overlapping + out-of-bounds rects */
    dirty_clear(&d);
    paint_rect(g_back, -5, 10, 40, 30, 0x00112233u);
    dirty_add(&d, -5, 10, 40, 30, TEST_W, TEST_H);
    paint_rect(g_back, 780, 585, 50, 50, 0x00445566u);
    dirty_add(&d, 780, 585, 50, 50, TEST_W, TEST_H);
    paint_rect(g_back, 300, 200, 120, 80, 0x00778899u);
    dirty_add(&d, 300, 200, 120, 80, TEST_W, TEST_H);
    sync_back_to_gfx();
    gfx_flip_dirty(&d);
    CHECK(memcmp(g_lfb, g_back, sizeof g_lfb) == 0,
          "clamped and disjoint dirty rects omit zero pixels");

    /* 4. 200 randomized multi-rect frames */
    uint32_t rng = 0xCAFEBABEu;
    bool all_exact = true;
    for (int f = 0; f < 200; f++) {
        dirty_clear(&d);
        int ops = 1 + (int)(rng % 12u);
        for (int k = 0; k < ops; k++) {
            rng = rng * 1664525u + 1013904223u;
            int x = (int)(rng % (TEST_W + 40)) - 20;
            rng = rng * 1664525u + 1013904223u;
            int y = (int)(rng % (TEST_H + 40)) - 20;
            rng = rng * 1664525u + 1013904223u;
            int w = 1 + (int)(rng % 200u);
            rng = rng * 1664525u + 1013904223u;
            int h = 1 + (int)(rng % 150u);
            rng = rng * 1664525u + 1013904223u;
            uint32_t col = rng & 0x00FFFFFFu;
            paint_rect(g_back, x, y, w, h, col);
            dirty_add(&d, x, y, w, h, TEST_W, TEST_H);
        }
        sync_back_to_gfx();
        gfx_flip_dirty(&d);
        if (memcmp(g_lfb, g_back, sizeof g_lfb) != 0) {
            all_exact = false;
            break;
        }
    }
    CHECK(all_exact, "200 randomized multi-rect frames match back buffer pixel-for-pixel");

    gfx_close();
    printf("compositor damage test: %d failure(s)\n", fails);
    return fails ? 1 : 0;
}
