/* Linux compat stage 2: true concurrency (timer preemption), kill(), a crashing child, process isolation of faults. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>
#include <time.h>
#include <sys/wait.h>
static int fail(int n, const char *m) { printf("lxmulti FAIL %d: %s\n", n, m); exit(n); }
static long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000 + t.tv_nsec / 1000000; }
int main(void) {
    int st;
    /* 1. two CPU-bound children, each burns 300 ms of wall time. Serial execution would need >= 600 ms. */
    long t0 = now_ms();
    fflush(stdout);
    for (int i = 0; i < 2; i++) { if (fork() == 0) { long e = now_ms() + 300; volatile unsigned long spin = 0; while (now_ms() < e) spin++; _exit(10 + i); } }
    int codes = 0; for (int i = 0; i < 2; i++) { pid_t k = wait(&st); if (k <= 0 || !WIFEXITED(st)) fail(1, "wait"); codes += WEXITSTATUS(st); }
    long dt = now_ms() - t0;
    printf("two 300 ms burners finished after %ld ms\n", dt);
    if (codes != 21) fail(2, "burner exit codes");
    if (dt < 290 || dt > 520) fail(3, "burners did not run concurrently (timer preemption)");
    /* 2. a user-mode spinner that never makes a syscall is preempted: the parent still gets to run and kill it */
    fflush(stdout);
    pid_t sp = fork(); if (sp == 0) { for (;;) __asm__ volatile("pause"); }
    usleep(40000);
    if (kill(sp, SIGKILL) != 0) fail(4, "kill");
    if (waitpid(sp, &st, 0) != sp || !WIFSIGNALED(st) || WTERMSIG(st) != SIGKILL) { printf("st=%x\n", st); fail(5, "spinner must be reported as killed by SIGKILL"); }
    errno = 0; if (kill(sp, 0) != -1 || errno != ESRCH) fail(6, "kill(reaped pid, 0) must be ESRCH");
    /* 3. a child that dereferences NULL dies with SIGSEGV, the parent is unaffected */
    fflush(stdout);
    pid_t bad = fork(); if (bad == 0) { *(volatile int *)0 = 1; _exit(0); }
    if (waitpid(bad, &st, 0) != bad || !WIFSIGNALED(st) || WTERMSIG(st) != SIGSEGV) { printf("st=%x\n", st); fail(7, "NULL write must kill the child with SIGSEGV"); }
    /* 4. sleeping children wake in order of their deadlines */
    int p[2]; if (pipe(p)) fail(8, "pipe");
    fflush(stdout);
    for (int i = 3; i >= 1; i--) if (fork() == 0) { usleep(i * 40000); char c = (char)('0' + i); write(p[1], &c, 1); _exit(0); }
    close(p[1]); char order[8] = {0}; int n = 0, r; while (n < 3 && (r = read(p[0], order + n, 3 - n)) > 0) n += r;
    while (wait(&st) > 0) {}
    if (strcmp(order, "123")) { printf("order=%s\n", order); fail(9, "sleep wake order"); }
    /* 4b. orphan: grandchild survives its parent and is reparented */
    fflush(stdout);
    pid_t mid = fork(); if (mid == 0) { if (fork() == 0) { usleep(20000); _exit(0); } _exit(0); }
    if (waitpid(mid, &st, 0) != mid) fail(10, "mid");
    while (wait(&st) > 0) {}                                   /* the orphan is now our child (reparented to pid 1) */
    printf("lxmulti OK\n");
    return 42;
}
