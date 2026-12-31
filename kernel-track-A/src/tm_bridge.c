/* Task manager service (SVC kind 16). The model (sort/filter/CPU%/kill policy) is the Rust crate saar_tm; this file only
 * snapshots the process table into it. arg = op | (value << 8):
 *   0 refresh -> visible rows   1 set sort (value = key | desc<<8)   2 set filter (buf = char[32])
 *   3 summary (buf = 40 bytes)  4 row (value = idx, buf = 68 bytes)  5 kill (value = pid) -> 0 / -3 unknown / -4 protected */
#include "kernel.h"
#include "proc.h"
#include <stdint.h>
#include <string.h>

typedef struct { int32_t pid, ppid, state; uint8_t native, thread; uint16_t nthr; uint32_t mem_kib, cpu_ticks; char name[32]; } tm_raw_t;
typedef struct { int32_t pid, ppid; uint32_t cpu_x10, mem_kib; int32_t state; uint8_t native, thread; uint16_t nthr; char name[32]; char state_str[12]; } tm_row_t;
typedef struct { uint32_t procs, running, runnable, blocked, sleeping, zombies, total_cpu_x10, pad; uint64_t total_mem_kib; } tm_sum_t;

extern void *saar_tm_new(void) __attribute__((weak));
extern int saar_tm_update(void *, const tm_raw_t *, size_t, uint32_t) __attribute__((weak));
extern int saar_tm_set_sort(void *, int, int) __attribute__((weak));
extern int saar_tm_set_filter(void *, const char *) __attribute__((weak));
extern int saar_tm_count(void *) __attribute__((weak));
extern int saar_tm_row(void *, uint32_t, tm_row_t *) __attribute__((weak));
extern int saar_tm_summary(void *, tm_sum_t *) __attribute__((weak));
extern int saar_tm_set_self(void *, int) __attribute__((weak));
extern int saar_tm_can_kill(void *, int) __attribute__((weak));

static int tm_snapshot(void *h) {
    static tm_raw_t raw[64];
    size_t n = 0;
    for (int i = 0; i < 256 && n < 64; i++) {
        proc_t *p = proc_slot(i);
        if (!p) continue;
        tm_raw_t *r = &raw[n++];
        memset(r, 0, sizeof *r);
        r->pid = p->pid; r->ppid = p->ppid; r->state = p->state; r->native = p->native; r->thread = p->thread;
        r->nthr = (uint16_t)p->nthr; r->cpu_ticks = p->cpu_ticks;
        r->mem_kib = p->brk > p->brk_base ? (uint32_t)((p->brk - p->brk_base) >> 10) : 0;
        memcpy(r->name, p->name, 31);
    }
    return saar_tm_update(h, raw, n, timer_ticks());
}

int64_t tm_svc(uint64_t arg, uint64_t buf, bool (*range_ok)(uint64_t, uint64_t, bool)) {
    static void *h;
    if (!saar_tm_new || !saar_tm_update) return -1;
    if (!h) h = saar_tm_new();
    if (!h) return -1;
    uint32_t op = (uint32_t)(arg & 0xFF), v = (uint32_t)(arg >> 8);
    proc_t *me = proc_cur();
    if (me) saar_tm_set_self(h, me->pid);
    int64_t r;
#ifndef HOSTED
    uint8_t fx[512] __attribute__((aligned(16))); __asm__ volatile("fxsave %0" : "=m"(fx));
#endif
    switch (op) {
    case 0: r = tm_snapshot(h) < 0 ? -1 : saar_tm_count(h); break;
    case 1: r = saar_tm_set_sort(h, (int)(v & 0xFF), (int)((v >> 8) & 1)); break;
    case 2: { char f[32];
        if (!range_ok(buf, 32, false)) { r = -1; break; }
        memcpy(f, (const void *)(uintptr_t)buf, 32); f[31] = 0;
        r = saar_tm_set_filter(h, f); break; }
    case 3: if (!range_ok(buf, sizeof(tm_sum_t), true)) { r = -1; break; }
        { tm_sum_t s; memset(&s, 0, sizeof s); r = saar_tm_summary(h, &s); memcpy((void *)(uintptr_t)buf, &s, sizeof s); } break;
    case 4: if (!range_ok(buf, sizeof(tm_row_t), true)) { r = -1; break; }
        { tm_row_t w; memset(&w, 0, sizeof w); r = saar_tm_row(h, v, &w); if (r == 0) memcpy((void *)(uintptr_t)buf, &w, sizeof w); } break;
    case 5: r = saar_tm_can_kill(h, (int)v);
        if (r == 0) { proc_t *q = proc_find((int)v); r = q ? (proc_kill((int)v, 9) < 0 ? -3 : 0) : -3; } break;
    default: r = -1;
    }
#ifndef HOSTED
    __asm__ volatile("fxrstor %0" :: "m"(fx));
#endif
    return r;
}
