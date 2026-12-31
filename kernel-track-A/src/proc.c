#include "proc.h"
#include "port.h"

#define E_CHILD 10
#define E_SRCH 3
#define E_NOMEM 12
static proc_t procs[MAX_PROCS];
static proc_t *current;
static uint64_t boot_ksp;
static int next_pid = 1;
static bool boot_driven;
static char child_tag;                                         /* wait_obj of a parent blocked in wait4() */
extern struct { uint32_t res0; uint64_t rsp0; } __attribute__((packed)) tss_entry;
extern void switch_to(uint64_t *old_ksp, uint64_t new_ksp);
extern void isr_return(void);

const uint8_t proc_fx_init[512] __attribute__((aligned(16))) = { 0x7F, 0x03, [24] = 0x80, 0x1F };   /* FCW=0x37F, MXCSR=0x1F80 */

static inline uint64_t rdmsr(uint32_t m) { uint32_t lo, hi; __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(m)); return ((uint64_t)hi << 32) | lo; }
static inline void wrmsr(uint32_t m, uint64_t v) { __asm__ volatile("wrmsr" : : "c"(m), "a"((uint32_t)v), "d"((uint32_t)(v >> 32))); }

proc_t *proc_cur(void) { return current; }
proc_t *proc_find(int pid) { for (int i = 0; i < MAX_PROCS; i++) if (procs[i].state != PS_FREE && procs[i].pid == pid) return &procs[i]; return NULL; }
proc_t *proc_slot(int i) { return (i >= 0 && i < MAX_PROCS && procs[i].state != PS_FREE) ? &procs[i] : NULL; }
int proc_count(void) { int n = 0; for (int i = 0; i < MAX_PROCS; i++) if (procs[i].state != PS_FREE) n++; return n; }

/* Fair-share policy lives in the Rust crate saar_sched (weak: without it the scheduler falls back to plain round-robin). */
extern int  saar_sched_add(int, int) __attribute__((weak));
extern int  saar_sched_remove(int) __attribute__((weak));
extern int  saar_sched_charge(int) __attribute__((weak));
extern int  saar_sched_wake(int) __attribute__((weak));
extern int  saar_sched_set_nice(int, int) __attribute__((weak));
extern int  saar_sched_get_nice(int) __attribute__((weak));
extern int  saar_sched_pick(uint32_t) __attribute__((weak));
extern int  saar_sched_yield(int, uint32_t) __attribute__((weak));
_Static_assert(MAX_PROCS <= 32, "saar_sched tracks slots in a 32-bit mask");
static uint32_t sched_seen;                                  /* slots that were runnable at the previous decision */
static int sched_choose(bool include_running) {
    uint32_t mask = 0;
    for (int i = 0; i < MAX_PROCS; i++) {
        int st = procs[i].state;
        if (st == PS_RUNNABLE || (include_running && st == PS_RUNNING)) mask |= 1u << i;
    }
    uint32_t woke = mask & ~sched_seen;                      /* slept/blocked since last time: cap the credit it saved up */
    for (int i = 0; i < MAX_PROCS; i++) if (woke & (1u << i)) saar_sched_wake(i);
    sched_seen = mask;
    return saar_sched_pick(mask);
}
int proc_get_nice(int pid) {                                 /* pid 0 = caller; returns nice or -1000 when unknown */
    proc_t *p = pid == 0 ? current : proc_find(pid);
    if (!p || p->state == PS_FREE || !saar_sched_get_nice) return -1000;
    return saar_sched_get_nice((int)(p - procs));
}
int proc_set_nice(int pid, int nice) {                       /* 0 ok, -1 unknown process */
    proc_t *p = pid == 0 ? current : proc_find(pid);
    if (!p || p->state == PS_FREE || !saar_sched_set_nice) return -1;
    return saar_sched_set_nice((int)(p - procs), nice) < 0 ? -1 : 0;
}

proc_t *proc_create(proc_t *parent) {
    for (int i = 0; i < MAX_PROCS; i++) {
        proc_t *p = &procs[i];
        if (p->state != PS_FREE) continue;
        uint32_t k = pmm_alloc_contiguous(KSTACK_FRAMES); if (!k) return NULL;
        if (!parent && proc_count() == 0) next_pid = 1;
        memset(p, 0, sizeof *p);
        p->kbase = k; p->ktop = (uint64_t)k + KSTACK_FRAMES * 4096ull;
        p->pid = next_pid++; p->ppid = parent ? parent->tgid : 0;
        p->tgid = p->pid; p->grp = p; p->nthr = 1;
        memcpy(p->fx, proc_fx_init, 512);
        p->state = PS_BLOCKED;                                 /* not schedulable until proc_start() */
        if (saar_sched_add) saar_sched_add(i, parent && saar_sched_get_nice ? saar_sched_get_nice((int)(parent - procs)) : 0);
        return p;
    }
    return NULL;
}
proc_t *proc_thread_create(proc_t *parent) {
    proc_t *p = proc_create(parent);
    if (!p) return NULL;
    proc_t *g = parent->grp;
    p->ppid = parent->ppid; p->tgid = g->tgid; p->grp = g; p->thread = 1; p->nthr = 0;
    p->as = parent->as; g->nthr++;
    p->sig_blocked = parent->sig_blocked;
    memcpy(p->name, parent->name, sizeof p->name);
    return p;
}
static void free_slot(proc_t *p) {
    if (saar_sched_remove) saar_sched_remove((int)(p - procs)), sched_seen &= ~(1u << (p - procs));
    if (p->kbase) { for (uint32_t i = 0; i < KSTACK_FRAMES; i++) pmm_free_frame((uint32_t)p->kbase + i * 4096u); }
    memset(p, 0, sizeof *p);
}
static void release_as(proc_t *p) {                          /* drop p's reference; the last thread frees the space (never the live one) */
    vm_space_t *a = p->as; if (!a) return;
    p->as = NULL;
    if (--p->grp->nthr == 0) vmm_space_destroy(a);
}
void proc_discard(proc_t *p) {
    if (p->thread) { p->grp->nthr--; free_slot(p); return; }
    if (p->as && p->as != vmm_current()) vmm_space_destroy(p->as);
    linux_proc_cleanup(p); free_slot(p);
}

void proc_start(proc_t *p, const regs_t *f) {
    uint64_t *top = (uint64_t *)(uintptr_t)p->ktop;
    regs_t *fr = (regs_t *)((uint8_t *)top - sizeof(regs_t));
    *fr = *f;
    uint64_t *sw = (uint64_t *)fr;
    *--sw = (uint64_t)(uintptr_t)isr_return;                  /* switch_to's `ret` lands here, rsp = start of the saved regs_t */
    for (int i = 0; i < 6; i++) *--sw = 0;                    /* rbp rbx r12 r13 r14 r15 */
    p->ksp = (uint64_t)(uintptr_t)sw;
    p->state = PS_RUNNABLE;
}

/* ------------------------------------------------------------------ scheduler (interrupts are off whenever this runs) */
static proc_t *pick_next(void) {
    uint32_t now = timer_ticks();
    if (saar_sched_pick) {
        for (int i = 0; i < MAX_PROCS; i++) {
            proc_t *p = &procs[i];
            if (p->state == PS_ZOMBIE && p->detached && p != current) { free_slot(p); continue; }
            if (p->state == PS_SLEEPING && (int32_t)(now - p->wake_tick) >= 0) p->state = PS_RUNNABLE;
        }
        int s = sched_choose(true);
        return s >= 0 ? &procs[s] : NULL;
    }
    int start = current ? (int)(current - procs) + 1 : 0;
    for (int i = 0; i < MAX_PROCS; i++) {
        proc_t *p = &procs[(start + i) % MAX_PROCS];
        if (p->state == PS_ZOMBIE && p->detached && p != current) { free_slot(p); continue; }
        if (p->state == PS_SLEEPING && (int32_t)(now - p->wake_tick) >= 0) p->state = PS_RUNNABLE;
        if (p->state == PS_RUNNABLE || p->state == PS_RUNNING) return p;
    }
    return NULL;
}
static void do_switch(proc_t *to) {                           /* to == NULL: back to the boot task */
    proc_t *from = current;
    if (from) { __asm__ volatile("fxsave %0" : "=m"(*(uint8_t (*)[512])from->fx)); from->fs_base = rdmsr(0xC0000100); }
    current = to;
    uint64_t *save = from ? &from->ksp : &boot_ksp;
    uint64_t next;
    if (to) {
        to->state = PS_RUNNING;
        vmm_switch(to->as); tss_entry.rsp0 = to->ktop;
        __asm__ volatile("fxrstor %0" : : "m"(*(const uint8_t (*)[512])to->fx));
        wrmsr(0xC0000100, to->fs_base);
        next = to->ksp;
    } else {
        vmm_switch(NULL); wrmsr(0xC0000100, 0); next = boot_ksp;
    }
    switch_to(save, next);
}
static void schedule(void) {
    if (boot_driven) { if (current) do_switch(NULL); return; }       /* desktop mode: the GUI loop in the boot task decides who runs next */
    proc_t *n = pick_next();
    if (n == current) { if (n) n->state = PS_RUNNING; return; }
    if (!n && !current) return;
    do_switch(n);                                             /* n == NULL: nothing runnable, boot task idles / checks for deadlock */
}
static volatile bool resched_pending;                       /* a tick expired while the task was inside the kernel (syscall) */
void proc_tick(bool user) {                                  /* every timer tick while a Linux process is current, ring 3 or ring 0 */
    if (!current || current->state != PS_RUNNING) return;
    current->cpu_ticks++;
    if (saar_sched_charge) saar_sched_charge((int)(current - procs));   /* kernel time counts too, or syscall-heavy tasks would run for free */
    if (!user) { resched_pending = true; return; }           /* the kernel is not preemptible: switch when the syscall returns */
    resched_pending = false;
    current->state = PS_RUNNABLE;
    schedule();
}
void proc_resched_check(void) {                              /* called on the way back to user mode */
    if (!resched_pending) return;
    resched_pending = false;
    if (current && current->state == PS_RUNNING) { current->state = PS_RUNNABLE; schedule(); }
}
void proc_yield(void) {
    if (!current || current->state != PS_RUNNING) return;
    current->state = PS_RUNNABLE;
    if (saar_sched_yield) {                                  /* go behind every other runnable task, otherwise the fair picker would choose us again */
        uint32_t mask = 0;
        for (int i = 0; i < MAX_PROCS; i++) if (procs[i].state == PS_RUNNABLE) mask |= 1u << i;
        saar_sched_yield((int)(current - procs), mask);
    }
    schedule();
}
void proc_yield_blocked(void) { schedule(); }
void proc_block_on(void *obj) { current->state = PS_BLOCKED; current->wait_obj = obj; schedule(); }
void proc_wake(void *obj) { for (int i = 0; i < MAX_PROCS; i++) if (procs[i].state == PS_BLOCKED && procs[i].wait_obj == obj) { procs[i].state = PS_RUNNABLE; procs[i].wait_obj = NULL; } }
void proc_sleep_ms(uint32_t ms) {
    uint32_t n = (uint32_t)((uint64_t)ms * timer_hz() / 1000); if (!n && ms) n = 1;
    current->wake_tick = timer_ticks() + n; current->state = PS_SLEEPING; schedule();
}

void proc_vfork_release(proc_t *c) {
    if (!c->vparent) return;
    c->vparent->vfork_wait = 0; proc_wake(&c->vparent->vfork_wait); c->vparent = NULL;
}
/* ------------------------------------------------------------------ exit / wait / kill */
static void make_zombie(proc_t *p, int status, uint32_t code) {
    linux_proc_cleanup(p);
    release_as(p);
    p->status = status; p->code = code; p->state = PS_ZOMBIE; p->futex_addr = 0;
    proc_vfork_release(p);
    for (int i = 0; i < MAX_PROCS; i++) if (procs[i].vparent == p) procs[i].vparent = NULL;   /* suspended parent died: nobody to release */
    if (p->thread) { p->detached = 1; return; }               /* nobody waits for a thread */
    for (int i = 0; i < MAX_PROCS; i++) if (procs[i].state != PS_FREE && procs[i].ppid == p->pid && &procs[i] != p) procs[i].ppid = 1;   /* orphans go to pid 1 */
    for (int i = 0; i < MAX_PROCS; i++) {
        proc_t *w = &procs[i];
        if (w->state == PS_BLOCKED && w->wait_obj == &child_tag && (w->tgid == p->ppid || (p->pid != 1 && w->tgid == 1))) { w->state = PS_RUNNABLE; w->wait_obj = NULL; }
    }
}
static void kill_others(proc_t *self, int status, uint32_t code) {   /* every other thread of self's process (leader last so it keeps the exit status) */
    proc_t *g = self->grp;
    for (int i = 0; i < MAX_PROCS; i++) { proc_t *q = &procs[i]; if (q->state != PS_FREE && q->state != PS_ZOMBIE && q->grp == g && q != self && q != g) make_zombie(q, status, code); }
    if (g != self && g->state != PS_ZOMBIE) make_zombie(g, status, code);
}
void proc_exit(int status, uint32_t code) {                   /* whole process (exit_group, fatal signal, fault) */
    proc_t *p = current;
    vmm_switch(NULL);                                         /* kernel text/stack are identity-mapped everywhere: safe to leave the process space now */
    __asm__ volatile("mov %0, %%ds" : : "r"(0x10));
    kill_others(p, status, code);
    make_zombie(p, status, code);
    schedule();
    kpanic("proc_exit: zombie was rescheduled");
}
void proc_exit_thread(void) {
    proc_t *p = current;
    vmm_switch(NULL);
    __asm__ volatile("mov %0, %%ds" : : "r"(0x10));
    make_zombie(p, 0, 0);
    schedule();
    kpanic("proc_exit_thread: zombie was rescheduled");
}
void proc_group_kill(proc_t *q, int sig) {
    uint32_t code = 128u + (uint32_t)(sig & 63);
    if (q->grp == current->grp) { kprintf("[linux] killed itself with signal %u\n", (unsigned)sig); proc_exit(sig & 127, code); }
    if (q->state == PS_ZOMBIE) return;
    kill_others(q, sig & 127, code);
    make_zombie(q, sig & 127, code);
}
int proc_wait(int pid, int *status, int options) {
    for (;;) {
        bool has = false;
        for (int i = 0; i < MAX_PROCS; i++) {
            proc_t *q = &procs[i];
            if (q->state == PS_FREE || q->thread || q->ppid != current->tgid) continue;
            if (pid > 0 && q->pid != pid) continue;
            has = true;
            if (q->state == PS_ZOMBIE) { int r = q->pid; *status = q->status; free_slot(q); return r; }
        }
        if (!has) return -E_CHILD;
        if (options & 1) return 0;                            /* WNOHANG */
        proc_block_on(&child_tag);
        if (current->sig_pending & ~current->sig_blocked) return -LX_ERESTART;
    }
}
int proc_kill(int pid, int sig) {                             /* hard kill by pid (used for SIGKILL-class delivery) */
    proc_t *q = proc_find(pid);
    if (!q || q->state == PS_ZOMBIE) return -E_SRCH;
    if (sig <= 0 || sig > 64) return -22;
    proc_group_kill(q, sig);
    return 0;
}
void proc_wake_signal(proc_t *t) {
    if (t->state == PS_BLOCKED || t->state == PS_SLEEPING) { t->sig_wake = 1; t->state = PS_RUNNABLE; t->wait_obj = NULL; }
}

/* ------------------------------------------------------------------ futex (private: key = address space + address) */
int proc_futex_wake(uint64_t addr, vm_space_t *as, int n) {
    int woke = 0;
    for (int i = 0; i < MAX_PROCS && woke < n; i++) {
        proc_t *q = &procs[i];
        if ((q->state == PS_BLOCKED || q->state == PS_SLEEPING) && q->futex_addr == addr && q->futex_as == as) { q->futex_addr = 0; q->state = PS_RUNNABLE; woke++; }
    }
    return woke;
}
int proc_futex_wait(uint64_t addr, vm_space_t *as, uint32_t timeout_ms, bool timed) {
    proc_t *p = current;
    p->futex_addr = addr; p->futex_as = as; p->sig_wake = 0;
    if (timed) {
        uint32_t n = (uint32_t)((uint64_t)timeout_ms * timer_hz() / 1000); if (!n) n = 1;
        p->wake_tick = timer_ticks() + n; p->state = PS_SLEEPING;
    } else { p->state = PS_BLOCKED; p->wait_obj = &p->futex_addr; }
    schedule();
    if (!p->futex_addr) return 0;                             /* a wake took the entry away */
    p->futex_addr = 0;
    if (p->sig_wake) { p->sig_wake = 0; return 2; }
    return timed ? 1 : 2;
}

/* ------------------------------------------------------------------ boot task */
int proc_run_root(proc_t *root, uint32_t *code) {

    for (;;) {
        if (root->state == PS_ZOMBIE) break;
        proc_t *n = pick_next();
        if (n) { do_switch(n); continue; }
        bool sleeper = false;
        for (int i = 0; i < MAX_PROCS; i++) if (procs[i].state == PS_SLEEPING) sleeper = true;
        if (sleeper) { __asm__ volatile("sti; hlt; cli"); continue; }
        kprintf("[proc] deadlock: every process is blocked, killing them\n");
        for (int i = 0; i < MAX_PROCS; i++) if (procs[i].state == PS_BLOCKED) make_zombie(&procs[i], 9, 128 + 9);
    }
    *code = root->code;
    int killed = 0;
    for (int i = 0; i < MAX_PROCS; i++) {
        proc_t *p = &procs[i];
        if (p->state == PS_FREE) continue;
        if (p != root && p->state != PS_ZOMBIE) { make_zombie(p, 9, 128 + 9); killed++; }
    }
    if (killed) kprintf("[proc] root exited: %d leftover process(es) killed\n", killed);
    for (int i = 0; i < MAX_PROCS; i++) if (procs[i].state != PS_FREE) free_slot(&procs[i]);
    current = NULL;
    __asm__ volatile("mov %0, %%ds; mov %0, %%es" : : "r"(0x10));
    wrmsr(0xC0000100, 0);
    return 0;
}

/* ------------------------------------------------------------------ desktop (boot-driven) scheduling for native apps */
void proc_set_boot_driven(bool on) { boot_driven = on; }
void proc_run_slice(void) {
    uint64_t fl; __asm__ volatile("pushfq; pop %0; cli" : "=r"(fl));
    uint32_t now = timer_ticks();
    for (int i = 0; i < MAX_PROCS; i++) {
        proc_t *p = &procs[i];
        if (p->state == PS_ZOMBIE && p->detached) { free_slot(p); continue; }
        if (p->state == PS_SLEEPING && (int32_t)(now - p->wake_tick) >= 0) p->state = PS_RUNNABLE;
        if (!saar_sched_pick && p->state == PS_RUNNABLE) do_switch(p);   /* fallback: plain round-robin */
    }
    if (saar_sched_pick) {                                           /* fair share: as many slices as there are runnable tasks, lowest virtual runtime first */
        int n = 0;
        for (int i = 0; i < MAX_PROCS; i++) if (procs[i].state == PS_RUNNABLE) n++;
        while (n-- > 0) {
            int s = sched_choose(false);
            if (s < 0) break;
            do_switch(&procs[s]);                                    /* returns when it blocks, sleeps, is preempted or exits */
        }
    }
    if (fl & 0x200) __asm__ volatile("sti");
}
bool proc_native_reap(int *slot, uint32_t *code, int *pid) {
    for (int i = 0; i < MAX_PROCS; i++) {
        proc_t *p = &procs[i];
        if (p->state == PS_ZOMBIE && p->native) { *slot = p->slot; *code = p->code; *pid = p->pid; free_slot(p); return true; }
    }
    return false;
}
void proc_kill_natives(void) {
    for (int i = 0; i < MAX_PROCS; i++) if (procs[i].native && procs[i].state != PS_ZOMBIE && procs[i].state != PS_FREE) make_zombie(&procs[i], 9, 128 + 9);
}
