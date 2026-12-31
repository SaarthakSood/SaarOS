/* Linux compat stage 3: signal delivery (handlers, masks, sigreturn, sigaltstack, faults, kill between processes, pthread_kill). */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <setjmp.h>
#include <time.h>
#include <math.h>
#include <pthread.h>
#include <ucontext.h>
#include <sys/wait.h>
#include <sys/syscall.h>
static int fail(int n, const char *m) { printf("lxsig FAIL %d: %s\n", n, m); fflush(stdout); _exit(n); }
static volatile int got, got_signo, got_code; static volatile long got_sp;
static void h1(int s, siginfo_t *si, void *uc) { (void)uc; got++; got_signo = si ? si->si_signo : s; got_code = si ? si->si_code : 0; }
static volatile int order[8], on;
static void h_a(int s) { order[on++] = s; }
static sigjmp_buf jb; static volatile int segv_addr_ok;
static void h_segv(int s, siginfo_t *si, void *uc) { (void)s; (void)uc; segv_addr_ok = si->si_addr == (void *)0x1234 ? 1 : 0; siglongjmp(jb, 1); }
static void h_ill(int s, siginfo_t *si, void *uc) { (void)s; (void)si; ucontext_t *u = uc; u->uc_mcontext.gregs[REG_RIP] += 2; got++; }
static void h_alt(int s) { (void)s; int x; got_sp = (long)&x; got++; }
static volatile double fp_in_handler;
static void h_fp(int s) { (void)s; double a = 1.5; for (int i = 0; i < 50; i++) a = a * 1.01 + sqrt((double)i); fp_in_handler = a; got++; }
static volatile pthread_t thr_self; static volatile int thr_got, thr_tid, thr_ready;
static void h_thr(int s) { (void)s; thr_got = (int)syscall(SYS_gettid); }
static void *thr_main(void *a) { (void)a; thr_tid = (int)syscall(SYS_gettid); thr_ready = 1; for (int i = 0; i < 2000000 && !thr_got; i++) sched_yield(); return NULL; }
static volatile int resethand_runs; static void h_reset(int s) { (void)s; resethand_runs++; }
static volatile int nest_depth, nest_max; static void h_nest(int s) { (void)s; nest_depth++; if (nest_depth > nest_max) nest_max = nest_depth; if (nest_depth < 3) raise(SIGUSR2); nest_depth--; }

int main(void) {
    struct sigaction sa; memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = h1; sa.sa_flags = SA_SIGINFO; sigemptyset(&sa.sa_mask);
    if (sigaction(SIGUSR1, &sa, NULL)) fail(1, "sigaction");
    raise(SIGUSR1);
    if (got != 1 || got_signo != SIGUSR1) fail(2, "raise -> handler with siginfo");
    kill(getpid(), SIGUSR1); if (got != 2 || got_code != 0) fail(3, "kill(self)");
    sigset_t m, old, pend; sigemptyset(&m); sigaddset(&m, SIGUSR1);
    sigprocmask(SIG_BLOCK, &m, &old); raise(SIGUSR1);
    if (got != 2) fail(4, "blocked signal was delivered");
    sigpending(&pend); if (!sigismember(&pend, SIGUSR1)) fail(5, "sigpending");
    sigprocmask(SIG_SETMASK, &old, NULL); if (got != 3) fail(6, "unblock did not deliver");
    sigpending(&pend); if (sigismember(&pend, SIGUSR1)) fail(7, "still pending after delivery");
    /* lowest-numbered first, mask restored after handler returns */
    { struct sigaction a2; memset(&a2, 0, sizeof a2); a2.sa_handler = h_a; sigemptyset(&a2.sa_mask); sigaction(SIGUSR2, &a2, NULL); sigaction(SIGHUP, &a2, NULL);
      sigset_t b; sigemptyset(&b); sigaddset(&b, SIGUSR2); sigaddset(&b, SIGHUP); sigprocmask(SIG_BLOCK, &b, &old); raise(SIGUSR2); raise(SIGHUP); sigprocmask(SIG_SETMASK, &old, NULL);
      if (on != 2 || order[0] != SIGHUP || order[1] != SIGUSR2) fail(8, "delivery order"); sigset_t cur; sigprocmask(SIG_BLOCK, NULL, &cur); if (sigismember(&cur, SIGUSR1) || sigismember(&cur, SIGUSR2)) fail(9, "mask not restored by sigreturn"); }
    /* SIGSEGV handler + siglongjmp, si_addr */
    { struct sigaction s2; memset(&s2, 0, sizeof s2); s2.sa_sigaction = h_segv; s2.sa_flags = SA_SIGINFO | SA_NODEFER; sigaction(SIGSEGV, &s2, NULL);
      if (!sigsetjmp(jb, 1)) { *(volatile int *)0x1234 = 1; fail(10, "write to 0x1234 did not fault"); }
      if (!segv_addr_ok) fail(11, "si_addr"); }
    { int ok = 0; if (!sigsetjmp(jb, 1)) { *(volatile int *)0x1234 = 2; } else ok = 1; if (!ok) fail(12, "second fault recovery (mask restored by siglongjmp)"); }
    /* SIGILL: handler advances RIP in the ucontext */
    { struct sigaction s3; memset(&s3, 0, sizeof s3); s3.sa_sigaction = h_ill; s3.sa_flags = SA_SIGINFO; sigaction(SIGILL, &s3, NULL);
      int g0 = got; __asm__ volatile("ud2"); if (got != g0 + 1) fail(13, "SIGILL handler + modified rip"); }
    /* SIGFPE */
    { struct sigaction s4; memset(&s4, 0, sizeof s4); s4.sa_sigaction = h_segv; s4.sa_flags = SA_SIGINFO; sigaction(SIGFPE, &s4, NULL);
      volatile int z = 0; if (!sigsetjmp(jb, 1)) { volatile int q = 5 / z; (void)q; fail(14, "div by zero did not trap"); } }
    /* sigaltstack */
    { static char altbuf[16384]; stack_t ss = { .ss_sp = altbuf, .ss_size = sizeof altbuf, .ss_flags = 0 }; if (sigaltstack(&ss, NULL)) fail(15, "sigaltstack");
      struct sigaction s5; memset(&s5, 0, sizeof s5); s5.sa_handler = h_alt; s5.sa_flags = SA_ONSTACK; sigaction(SIGUSR2, &s5, NULL);
      int g0 = got; raise(SIGUSR2); if (got != g0 + 1) fail(16, "alt handler not run"); if (got_sp < (long)altbuf || got_sp > (long)altbuf + (long)sizeof altbuf) fail(17, "handler did not run on the alternate stack"); }
    /* SA_RESETHAND */
    { struct sigaction s6; memset(&s6, 0, sizeof s6); s6.sa_handler = h_reset; s6.sa_flags = SA_RESETHAND; sigaction(SIGUSR2, &s6, NULL);
      fflush(stdout); pid_t k = fork(); if (k == 0) { raise(SIGUSR2); if (resethand_runs != 1) _exit(3); raise(SIGUSR2); _exit(4); }
      int st; waitpid(k, &st, 0); if (!WIFSIGNALED(st) || WTERMSIG(st) != SIGUSR2) { printf("st=%x\n", st); fail(18, "SA_RESETHAND: second signal must use default action"); } }
    /* nesting: SA_NODEFER lets a handler be re-entered */
    { struct sigaction s7; memset(&s7, 0, sizeof s7); s7.sa_handler = h_nest; s7.sa_flags = SA_NODEFER; sigaction(SIGUSR2, &s7, NULL);
      nest_depth = 0; raise(SIGUSR2); if (nest_max != 3 || nest_depth != 0) { printf("max=%d\n", nest_max); fail(19, "SA_NODEFER nesting must reach depth 3"); } }
    /* FP state survives a signal that arrives from another process while this one is computing (timer-interrupt delivery path) */
    { struct sigaction s8; memset(&s8, 0, sizeof s8); s8.sa_handler = h_fp; sigaction(SIGUSR1, &s8, NULL);
      double ref = 0; for (int i = 1; i <= 3000000; i++) ref += sqrt((double)i) / (double)i;
      got = 0; fflush(stdout); pid_t par = getpid(); pid_t k = fork();
      if (k == 0) { struct timespec t = { 0, 30 * 1000000 }; nanosleep(&t, NULL); kill(par, SIGUSR1); _exit(0); }
      long ix = 0; double acc = 0; int bad = 0;
      for (int rep = 0; rep < 40 && !got; rep++) { acc = 0; for (int i = 1; i <= 3000000; i++) acc += sqrt((double)i) / (double)i; if (acc != ref) bad = 1; ix++; }
      int st; waitpid(k, &st, 0);
      if (!got) fail(20, "signal from another process was never delivered while computing"); if (bad) fail(21, "FP/integer state corrupted by signal delivery");
      if (fp_in_handler < 10) fail(22, "FP in handler"); (void)ix; }
    /* default actions between processes */
    { fflush(stdout); pid_t k = fork(); if (k == 0) { for (;;) sched_yield(); } kill(k, SIGTERM); int st; waitpid(k, &st, 0);
      if (!WIFSIGNALED(st) || WTERMSIG(st) != SIGTERM) fail(23, "SIGTERM default kills");
      k = fork(); if (k == 0) { sigset_t b; sigfillset(&b); sigprocmask(SIG_BLOCK, &b, NULL); for (;;) sched_yield(); } struct timespec t = { 0, 20 * 1000000 }; nanosleep(&t, NULL);
      kill(k, SIGKILL); waitpid(k, &st, 0); if (!WIFSIGNALED(st) || WTERMSIG(st) != SIGKILL) fail(24, "SIGKILL cannot be blocked");
      k = fork(); if (k == 0) { sigset_t b; sigemptyset(&b); sigaddset(&b, SIGTERM); sigprocmask(SIG_BLOCK, &b, NULL); nanosleep(&t, NULL); nanosleep(&t, NULL); _exit(5); }
      nanosleep(&t, NULL); kill(k, SIGTERM); waitpid(k, &st, 0); if (!WIFEXITED(st) || WEXITSTATUS(st) != 5) fail(25, "blocked SIGTERM must stay pending (child should exit 5 on its own)");
      k = fork(); if (k == 0) { signal(SIGTERM, SIG_IGN); nanosleep(&t, NULL); nanosleep(&t, NULL); _exit(6); } nanosleep(&t, NULL); kill(k, SIGTERM); waitpid(k, &st, 0);
      if (!WIFEXITED(st) || WEXITSTATUS(st) != 6) fail(26, "SIG_IGN"); if (kill(99999, 0) != -1 || errno != ESRCH) fail(27, "kill(nonexistent) must be ESRCH"); }
    /* sleeping child woken by a handled signal: nanosleep -> EINTR; sigsuspend returns after the handler */
    { struct sigaction s9; memset(&s9, 0, sizeof s9); s9.sa_handler = h_a; sigaction(SIGUSR1, &s9, NULL); on = 0; fflush(stdout); pid_t par = getpid(); pid_t k = fork();
      if (k == 0) { struct timespec t = { 0, 40 * 1000000 }; nanosleep(&t, NULL); kill(par, SIGUSR1); _exit(0); }
      struct timespec big = { 5, 0 }; int r = nanosleep(&big, NULL); if (r != -1 || errno != EINTR || on != 1) fail(28, "nanosleep must return EINTR after a handled signal");
      int st; waitpid(k, &st, 0);
      sigset_t b, o, e; sigemptyset(&b); sigaddset(&b, SIGUSR1); sigprocmask(SIG_BLOCK, &b, &o); on = 0; k = fork();
      if (k == 0) { struct timespec t = { 0, 40 * 1000000 }; nanosleep(&t, NULL); kill(par, SIGUSR1); _exit(0); }
      sigemptyset(&e); r = sigsuspend(&e); if (r != -1 || errno != EINTR || on != 1) fail(29, "sigsuspend"); waitpid(k, &st, 0); sigprocmask(SIG_SETMASK, &o, NULL); }
    /* signal to one thread of this process */
    { struct sigaction s10; memset(&s10, 0, sizeof s10); s10.sa_handler = h_thr; sigaction(SIGUSR2, &s10, NULL); pthread_t t; pthread_create(&t, NULL, thr_main, NULL);
      while (!thr_ready) sched_yield(); pthread_kill(t, SIGUSR2); pthread_join(t, NULL);
      if (!thr_got || thr_got != thr_tid || thr_got == getpid()) fail(30, "pthread_kill must run the handler in the target thread"); }
    printf("lxsig OK\n"); fflush(stdout);
    return 42;
}
