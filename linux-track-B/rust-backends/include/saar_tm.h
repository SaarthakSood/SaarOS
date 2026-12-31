#ifndef SAAR_TM_H
#define SAAR_TM_H
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct TmRaw { int32_t pid, ppid, state; uint8_t native, thread; uint16_t nthr; uint32_t mem_kib, cpu_ticks; char name[32]; } TmRaw;
typedef struct TmRow { int32_t pid, ppid; uint32_t cpu_x10, mem_kib; int32_t state; uint8_t native, thread; uint16_t nthr; char name[32]; char state_str[12]; } TmRow;
typedef struct TmSummary { uint32_t procs, running, runnable, blocked, sleeping, zombies, total_cpu_x10; uint64_t total_mem_kib; } TmSummary;
typedef struct TmHandle TmHandle;
/* Return codes: 0 ok, -1 null arg, -2 bad index, -3 not found, -4 protected, -5 invalid arg.
   States: 0 Free, 1 Runnable, 2 Running, 3 Blocked, 4 Sleeping, 5 Zombie. cpu_x10 = cpu percent * 10. */
TmHandle *saar_tm_new(void);
void saar_tm_free(TmHandle *h);
int32_t saar_tm_update(TmHandle *h, const TmRaw *raw, size_t n, uint32_t now_ticks);
int32_t saar_tm_set_sort(TmHandle *h, int32_t key, int32_t desc);   /* key: 0 pid, 1 name, 2 cpu, 3 mem, 4 state */
int32_t saar_tm_set_filter(TmHandle *h, const char *f);             /* NULL/"" clears; digits = exact pid; else name substring */
int32_t saar_tm_count(TmHandle *h);
int32_t saar_tm_row(TmHandle *h, uint32_t idx, TmRow *out);
int32_t saar_tm_summary(TmHandle *h, TmSummary *out);
int32_t saar_tm_set_self(TmHandle *h, int32_t pid);
int32_t saar_tm_can_kill(TmHandle *h, int32_t pid);                 /* 0 ok, -3 unknown, -4 self / zombie */
#ifdef __cplusplus
}
#endif
#endif
