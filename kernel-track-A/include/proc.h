#pragma once
#include "kernel.h"
/* v8.13 stage 2: Linux process model. One proc_t per Linux process: own PID, own address space (vm_space_t), own kernel stack,
 * own saved register/FPU state and own file-descriptor table. Scheduling is round-robin, preemptive from the timer tick while the
 * process is in ring 3, cooperative (blocking syscalls) inside the kernel. Kernel code itself is never preempted (interrupts stay off in syscalls). */
#define MAX_PROCS   32
#define LX_MAXFD    32
#define KSTACK_FRAMES 8                       /* 32 KiB per-process kernel stack */
enum { PS_FREE = 0, PS_RUNNABLE, PS_RUNNING, PS_BLOCKED, PS_SLEEPING, PS_ZOMBIE };
struct lfd;
typedef struct proc {
    int pid, ppid, state;
    vm_space_t *as;
    uint64_t kbase, ktop, ksp;                /* kernel stack: physical == virtual (identity map) */
    int status;                               /* wait4() status: (exit code << 8) or terminating signal */
    uint32_t code;                            /* shell-style code: exit n / 128+sig / 0xDEAD0000|exception */
    void *wait_obj; uint32_t wake_tick;
    uint64_t fs_base, brk_base, brk, brk_limit;
    struct lfd *fds[LX_MAXFD]; uint32_t cloexec;
    char name[32];
    /* stage 3: threads + signals. A thread is a proc_t that shares `as` and (through grp) fds/brk/sigactions with its leader. */
    uint32_t cpu_ticks;                        /* v0.13: timer ticks spent running (task manager CPU%) */
    uint8_t native; int slot;                  /* v8.14: a native (int 0x80) desktop app running as a process; slot = its GUI window slot */
    int tgid; struct proc *grp; int nthr;      /* tgid == pid for a leader; grp = leader; nthr (leader only) = live threads incl. leader */
    uint8_t thread, detached;
    uint64_t clear_tid;                        /* CLONE_CHILD_CLEARTID / set_tid_address: zeroed + futex-woken at thread exit */
    uint64_t futex_addr; vm_space_t *futex_as; uint8_t sig_wake;   /* futex_addr != 0 while waiting; sig_wake: woken by a signal */
    struct proc *vparent; uint8_t vfork_wait;  /* CLONE_VFORK: child->vparent is suspended (vfork_wait=1) until child execs/exits */
    uint64_t saved_mask; uint8_t use_saved;   /* rt_sigsuspend: the pre-call mask comes back through sigreturn */
    uint64_t sig_pending, sig_blocked, alt_sp, alt_size; uint32_t alt_flags; int sig_code; uint64_t sig_addr;
    struct { uint64_t handler, flags, restorer, mask; } sa[65];   /* meaningful in the leader only */
    uint8_t fx[512] __attribute__((aligned(16)));
} proc_t;

int proc_get_nice(int pid);                    /* pid 0 = caller; -1000 if unknown */
int proc_set_nice(int pid, int nice);          /* clamped to -20..19; 0 ok, -1 unknown */
proc_t *proc_cur(void);                       /* NULL when no Linux process is running (boot/kernel context) */
proc_t *proc_find(int pid);
proc_t *proc_slot(int i);
void    proc_yield(void);                     /* sched_yield */
void    proc_yield_blocked(void);             /* current is already marked blocked: switch away */
proc_t *proc_create(proc_t *parent);
proc_t *proc_thread_create(proc_t *parent);   /* new thread in parent's group (shares as); NULL if table/memory exhausted */
void    proc_exit_thread(void) __attribute__((noreturn));   /* only the calling thread ends (never the group leader) */
void    proc_group_kill(proc_t *q, int sig);   /* terminate every thread of q's process with `sig` (q may be current: then this never returns) */
void    proc_wake_signal(proc_t *t);          /* kick a blocked/sleeping thread so it can notice a pending signal */
int     proc_futex_wait(uint64_t addr, vm_space_t *as, uint32_t timeout_ms, bool timed);   /* 0 woken, 1 timed out, 2 signal */
int     proc_futex_wake(uint64_t addr, vm_space_t *as, int n);   /* as == NULL: addr is a physical address (shared mapping, works across processes) */
void    proc_vfork_release(proc_t *child);     /* CLONE_VFORK: let the suspended parent continue (child exec'd or exited) */
void    linux_signal_check(regs_t *r);        /* linux.c: deliver one pending signal into the ring-3 frame r */
bool    linux_fault_signal(regs_t *r, int sig, uint64_t addr, int code);   /* linux.c: true if a user handler took the fault */          /* PS_FREE slot -> new PCB with PID, kernel stack, fresh FPU state; NULL if table/memory exhausted */
void    proc_start(proc_t *p, const regs_t *user_frame);   /* build the first kernel-stack frame (returns to ring 3 through isr_return) and make it runnable */
void    proc_discard(proc_t *p);              /* free a never-started process */
int     proc_run_root(proc_t *root, uint32_t *code);      /* boot task: schedule until root exits, then kill and reap everything left */
void    proc_exit(int status, uint32_t code) __attribute__((noreturn));
#define LX_ERESTART 512                      /* internal: blocking syscall interrupted by a signal; linux.c turns it into EINTR or a restart */
int     proc_wait(int pid, int *status, int options); /* pid or 0 (WNOHANG, nothing ready) or -errno */
int     proc_kill(int pid, int sig);          /* 0 or -errno */
void    proc_block_on(void *obj);             /* sleep until proc_wake(obj) */
void    proc_wake(void *obj);
void    proc_sleep_ms(uint32_t ms);
void    proc_tick(bool user);                 /* timer IRQ while a Linux process is current: charge CPU time, preempt if it was in ring 3 */
void    proc_resched_check(void);             /* on the way back to user mode: switch if a tick expired inside the kernel */
int     proc_count(void);
void    proc_set_boot_driven(bool on);        /* desktop mode: schedule() always returns to the boot task (the GUI loop) */
void    proc_run_slice(void);                 /* boot task: give every runnable process one time slice */
bool    proc_native_reap(int *slot, uint32_t *code, int *pid);   /* a finished native app, freed; false when none */
void    proc_kill_natives(void);                     /* live (non-free) processes */
extern const uint8_t proc_fx_init[512];
void    linux_proc_cleanup(proc_t *p);        /* linux.c: close every fd */
