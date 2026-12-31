/* SaarOS hosted: native desktop apps (user/*.c) run as cooperative coroutines inside the desktop process.
 * Their `int 0x80` syscalls become host_sys() -> the REAL kernel syscall_handler (syscall.c), so window, drawing, file and
 * hardware behaviour is the same code as in the SaarOS kernel. Scheduling mirrors the kernel: proc_run_slice() gives each runnable
 * app one slice per desktop frame; blocking calls (proc_block_on / proc_sleep_ms / proc_yield) switch back to the desktop. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <ucontext.h>
#include <sys/mman.h>
#include <signal.h>
#include <sys/time.h>
#include "kernel.h"
#include "proc.h"

void syscall_handler(regs_t *r);
extern int app_hello_main(void), app_calc_main(void), app_notepad_main(void), app_files_main(void), app_settings_main(void), app_games_main(void);
/* deliberate crash-test apps: the warnings below are the point of these functions */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winfinite-recursion"
#pragma GCC diagnostic ignored "-Warray-bounds"
#pragma GCC diagnostic ignored "-Wreturn-type"
static int app_t_segv(void) { volatile int *p = (volatile int *)8; *p = 1; return 0; }
static int app_t_div(void) { int q, z = 0; __asm__ volatile("idivl %2" : "=a"(q) : "a"(1), "r"(z), "d"(0) : "cc"); return q; }
static int app_t_loop(void) { for (;;) __asm__ volatile("" ::: "memory"); }
static int app_t_stack(void) { volatile char b[4096]; b[0] = 1; return app_t_stack() + b[0]; }
#pragma GCC diagnostic pop
static int app_t_ok(void) { return 7; }
static const struct { const char *name; int (*fn)(void); } progs[] = {
    { "t_segv", app_t_segv }, { "t_div", app_t_div }, { "t_loop", app_t_loop }, { "t_stack", app_t_stack }, { "t_ok", app_t_ok },
    { "hello", app_hello_main }, { "calc", app_calc_main }, { "notepad", app_notepad_main },
    { "files", app_files_main }, { "settings", app_settings_main }, { "games", app_games_main },
};
#define NPROGS ((int)(sizeof progs / sizeof progs[0]))
#define STACK_BYTES (1u << 20)
#define GUARD_BYTES 4096u
#define HANG_US     5000000ull          /* an app that runs this long without yielding is killed */
#define HEAP_BYTES  (64u << 20)

static proc_t procs[MAX_PROCS];
static struct { ucontext_t ctx; void *stack; void *heap; int prog; } hp[MAX_PROCS];
static ucontext_t sched;
static int cur_idx = -1, next_pid = 2;
static uint64_t slice_start_us;
static volatile int in_sys;
static uint64_t now_us_(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u; }
static uint32_t now_ms_(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint32_t)(t.tv_sec * 1000u + t.tv_nsec / 1000000u); }

long host_sys(long n, long a, long b, long c, long d, long e) {
    regs_t r; memset(&r, 0, sizeof r);
    r.rax = (uint64_t)n; r.rbx = (uint64_t)a; r.rcx = (uint64_t)b; r.rdx = (uint64_t)c; r.rsi = (uint64_t)d; r.rdi = (uint64_t)e;
    in_sys++; syscall_handler(&r); in_sys--;
    long ret = (long)r.rax;
    if (cur_idx >= 0 && now_us_() - slice_start_us > 3000) proc_yield();   /* timer-tick preemption: an app that polls must not starve the desktop */
    return ret;
}

proc_t *proc_cur(void) { return cur_idx < 0 ? NULL : &procs[cur_idx]; }
proc_t *proc_find(int pid) { for (int i = 0; i < MAX_PROCS; i++) if (procs[i].state != PS_FREE && procs[i].pid == pid) return &procs[i]; return NULL; }
proc_t *proc_slot(int i) { return (i >= 0 && i < MAX_PROCS) ? &procs[i] : NULL; }
int proc_count(void) { int n = 0; for (int i = 0; i < MAX_PROCS; i++) if (procs[i].state != PS_FREE) n++; return n; }
void proc_set_boot_driven(bool on) { (void)on; }

static void switch_out(void) { int i = cur_idx; swapcontext(&hp[i].ctx, &sched); }
void proc_yield(void) { if (cur_idx < 0) return; procs[cur_idx].state = PS_RUNNABLE; switch_out(); }
void proc_yield_blocked(void) { if (cur_idx < 0) return; switch_out(); }
void proc_block_on(void *o) { if (cur_idx < 0) return; procs[cur_idx].wait_obj = o; procs[cur_idx].state = PS_BLOCKED; switch_out(); }
void proc_wake(void *o) { for (int i = 0; i < MAX_PROCS; i++) if (procs[i].state == PS_BLOCKED && procs[i].wait_obj == o) { procs[i].state = PS_RUNNABLE; procs[i].wait_obj = NULL; } }
void proc_sleep_ms(uint32_t ms) { if (cur_idx < 0) return; procs[cur_idx].wake_tick = now_ms_() + ms; procs[cur_idx].state = PS_SLEEPING; switch_out(); }
void proc_exit(int status, uint32_t code) {
    if (cur_idx >= 0) { procs[cur_idx].status = status; procs[cur_idx].code = code; procs[cur_idx].state = PS_ZOMBIE; switch_out(); }
    for (;;) ;
}

int proc_kill(int pid, int sig) {                        /* Task Manager "End Task"; same contract as the kernel's: 0 or -errno */
    proc_t *q = proc_find(pid);
    if (!q || q->state == PS_ZOMBIE) return -3;
    if (sig <= 0 || sig > 64) return -22;
    q->status = sig; q->code = 128u + (uint32_t)sig; q->state = PS_ZOMBIE;
    if (q - procs == cur_idx) switch_out();
    return 0;
}

static void tramp(unsigned idx) { int rc = progs[hp[idx].prog].fn(); proc_exit((rc & 0xFF) << 8, (uint32_t)rc); }

int usermode_spawn(const char *name, int slot) {
    int pi = -1; for (int i = 0; i < NPROGS; i++) if (!strcmp(name, progs[i].name)) pi = i;
    if (pi < 0) { fprintf(stderr, "[host] no hosted build of app '%s'\n", name); return -1; }
    int i = -1; for (int k = 0; k < MAX_PROCS; k++) if (procs[k].state == PS_FREE) { i = k; break; }
    if (i < 0) return -1;
    memset(&procs[i], 0, sizeof procs[i]);
    hp[i].stack = mmap(NULL, STACK_BYTES, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (hp[i].stack == MAP_FAILED) hp[i].stack = NULL; else mprotect(hp[i].stack, GUARD_BYTES, PROT_NONE);   /* guard page: stack overflow faults instead of corrupting memory */
    hp[i].heap = mmap(NULL, HEAP_BYTES, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (!hp[i].stack || hp[i].heap == MAP_FAILED) { if (hp[i].stack) munmap(hp[i].stack, STACK_BYTES); if (hp[i].heap != MAP_FAILED) munmap(hp[i].heap, HEAP_BYTES); hp[i].stack = NULL; return -1; }
    proc_t *p = &procs[i];
    p->pid = p->tgid = next_pid++; p->native = 1; p->slot = slot; p->grp = p; p->nthr = 1; p->state = PS_RUNNABLE;
    snprintf(p->name, sizeof p->name, "%s", name);
    p->brk_base = p->brk = (uint64_t)(uintptr_t)hp[i].heap; p->brk_limit = p->brk_base + HEAP_BYTES;
    hp[i].prog = pi;
    getcontext(&hp[i].ctx); hp[i].ctx.uc_stack.ss_sp = hp[i].stack; hp[i].ctx.uc_stack.ss_size = STACK_BYTES; hp[i].ctx.uc_link = &sched;
    makecontext(&hp[i].ctx, (void (*)(void))tramp, 1, (unsigned)i);
    return p->pid;
}

/* ---- crash containment: a fault or hang inside an app kills only that app (reported like a kernel ring-3 fault: 0xDEAD0000|vector) ---- */
static void kill_cur(uint32_t vec, const char *why, int sig) {
    int i = cur_idx;
    fprintf(stderr, "[host] app '%s' (pid %d) %s%s -> killed, desktop continues\n", progs[hp[i].prog].name, procs[i].pid, why, in_sys ? " (inside a syscall)" : "");
    in_sys = 0; (void)sig;
    procs[i].status = 0; procs[i].code = 0xDEAD0000u | vec; procs[i].state = PS_ZOMBIE;
    setcontext(&sched);                                   /* does not return; sched's saved mask has all signals unblocked */
}
static void on_fault(int sig, siginfo_t *si, void *uc) {
    (void)uc;
    if (cur_idx < 0) { signal(sig, SIG_DFL); raise(sig); return; }     /* fault in the desktop itself: not ours to hide; systemd restarts us */
    kill_cur(sig == SIGFPE ? 0 : sig == SIGILL ? 6 : 14, sig == SIGFPE ? "divide error" : sig == SIGILL ? "illegal instruction" : (si && si->si_addr && (uintptr_t)si->si_addr >= (uintptr_t)hp[cur_idx].stack && (uintptr_t)si->si_addr < (uintptr_t)hp[cur_idx].stack + GUARD_BYTES) ? "stack overflow" : "memory fault", sig);
}
static void on_alarm(int sig) {
    (void)sig;
    if (cur_idx >= 0 && now_us_() - slice_start_us > HANG_US) kill_cur(0xF0, "hung (no yield)", sig);
}
void host_crash_guard_init(void) {
    static char alt[64 * 1024];
    stack_t ss = { .ss_sp = alt, .ss_size = sizeof alt }; sigaltstack(&ss, NULL);
    struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_sigaction = on_fault; sigemptyset(&sa.sa_mask); sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
    sigaction(SIGSEGV, &sa, NULL); sigaction(SIGBUS, &sa, NULL); sigaction(SIGFPE, &sa, NULL); sigaction(SIGILL, &sa, NULL);
    struct sigaction al; memset(&al, 0, sizeof al); al.sa_handler = on_alarm; sigemptyset(&al.sa_mask); al.sa_flags = SA_RESTART | SA_ONSTACK;
    sigaction(SIGALRM, &al, NULL);
    struct itimerval it = { { 0, 500000 }, { 0, 500000 } }; setitimer(ITIMER_REAL, &it, NULL);
}
/* self-test (SAAROS_SELFTEST=1): spawn crashing/hanging apps without the GUI and check that every one is contained */
int host_crash_selftest(void) {
    const char *t[] = { "t_segv", "t_div", "t_stack", "t_loop", "t_ok" }; uint32_t want[] = { 0xDEAD000E, 0xDEAD0000, 0xDEAD000E, 0xDEAD00F0, 7 };
    int fails = 0;
    for (int k = 0; k < 5; k++) {
        int pid = usermode_spawn(t[k], k); if (pid < 0) { printf("FAIL spawn %s\n", t[k]); fails++; continue; }
        uint64_t t0 = now_us_(); int slot, rp; uint32_t code = 0; bool got = false;
        while (now_us_() - t0 < 9000000ull && !got) { proc_run_slice(); usleep(1000); got = proc_native_reap(&slot, &code, &rp); }
        bool ok = got && code == want[k];
        printf("%s %s: code 0x%X (want 0x%X)\n", ok ? "PASS" : "FAIL", t[k], code, want[k]); if (!ok) fails++;
    }
    /* desktop must still be able to run another app after all that */
    int pid = usermode_spawn("t_ok", 0); int slot, rp; uint32_t code = 0; proc_run_slice(); bool got = proc_native_reap(&slot, &code, &rp);
    printf("%s survivor app after crashes: code %u\n", (pid >= 0 && got && code == 7) ? "PASS" : "FAIL", code); if (!(pid >= 0 && got && code == 7)) fails++;
    printf("crash selftest: %d failure(s)\n", fails); return fails;
}

int wlhost_pump(void);
void proc_run_slice(void) {
    wlhost_pump();                                          /* Wayland clients: dispatch requests, forward input, frame callbacks */
    for (int i = 0; i < MAX_PROCS; i++) {
        proc_t *p = &procs[i];
        if (p->state == PS_SLEEPING && (int32_t)(now_ms_() - p->wake_tick) >= 0) p->state = PS_RUNNABLE;
        if (p->state != PS_RUNNABLE) continue;
        p->state = PS_RUNNING; cur_idx = i; slice_start_us = now_us_();
        swapcontext(&sched, &hp[i].ctx);
        cur_idx = -1;
    }
}
static void release(int i) { munmap(hp[i].stack, STACK_BYTES); munmap(hp[i].heap, HEAP_BYTES); hp[i].stack = NULL; memset(&procs[i], 0, sizeof procs[i]); procs[i].state = PS_FREE; }
bool proc_native_reap(int *slot, uint32_t *code, int *pid) {
    for (int i = 0; i < MAX_PROCS; i++) if (procs[i].state == PS_ZOMBIE && procs[i].native) { *slot = procs[i].slot; *code = procs[i].code; *pid = procs[i].pid; release(i); return true; }
    return false;
}
void proc_kill_natives(void) { for (int i = 0; i < MAX_PROCS; i++) if (procs[i].state != PS_FREE && procs[i].native) procs[i].state = PS_ZOMBIE; }

/* ---- memory-management calls from the syscall layer: host memory, no per-app address spaces ---- */
bool vmm_user_ok(uint64_t p, uint64_t len, bool w) { (void)p; (void)len; (void)w; return true; }
uint64_t vmm_mmap(uint64_t len, int prot) { (void)prot; void *m = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); return m == MAP_FAILED ? 0 : (uint64_t)(uintptr_t)m; }
int vmm_munmap(uint64_t a, uint64_t len) { return munmap((void *)(uintptr_t)a, len) ? -1 : 0; }
int vmm_mprotect(uint64_t a, uint64_t len, int prot) { (void)a; (void)len; (void)prot; return 0; }
void vmm_reset_user(void) {}
void usermode_exit(uint32_t code) { (void)code; fflush(NULL); exit(0); }
uint64_t user_brk, user_heap_base, user_heap_limit;
