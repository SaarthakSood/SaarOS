#include "kernel.h"
#include "config.h"

static uint64_t acc[PERF_N], cnt[PERF_N], tsc0;
static uint32_t tick0;
static const char *const names[PERF_N] = { "gfx_flip", "wallpaper render", "gui frame", "jpeg decode", "wp scale", "post_wall", "build_blur", "idle frames skipped" };

uint64_t perf_tsc(void) {
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}
void perf_init(void) { tsc0 = perf_tsc(); tick0 = (uint32_t)timer_ticks(); }
void perf_add(int id, uint64_t cycles) {
#if CONFIG_PERF
    if (id >= 0 && id < PERF_N) { acc[id] += cycles; cnt[id]++; }
#else
    (void)id; (void)cycles;
#endif
}
static uint64_t udiv64(uint64_t a, uint32_t b) {                 /* no libgcc: bitwise long division */
    uint64_t q = 0, r = 0;
    if (!b) return 0;
    for (int i = 63; i >= 0; i--) { r = (r << 1) | ((a >> i) & 1); if (r >= b) { r -= b; q |= 1ull << i; } }
    return q;
}
void perf_report(void) {
#if CONFIG_PERF
    uint32_t ms = ((uint32_t)timer_ticks() - tick0) * 10;      /* PIT is 100 Hz */
    if (!ms) return;
    uint32_t cpus = (uint32_t)udiv64(perf_tsc() - tsc0, ms * 1000);   /* cycles per microsecond */
    if (!cpus) return;
    kprintf("[perf] tsc ~%u MHz\n", cpus);
    for (int i = 0; i < PERF_N; i++) {
        if (!cnt[i]) continue;
        uint32_t avg_us = (uint32_t)udiv64(udiv64(acc[i], (uint32_t)cnt[i]), cpus);
        kprintf("[perf] %s: n=%u avg=%u us\n", names[i], (uint32_t)cnt[i], avg_us);
        acc[i] = cnt[i] = 0;
    }
#endif
}
