/* M1 ABI hardening: EINTR / SA_RESTART for pipe read + wait4, SIGPIPE (default, handler, ignore). */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <time.h>
#include <sys/wait.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#define FUTEX_WAIT 0
#define FUTEX_WAKE 1
#include <spawn.h>
extern char **environ;
static int fail(int n, const char *m) { printf("lxabi FAIL %d: %s\n", n, m); exit(n); }
static volatile int got;
static void h(int s) { (void)s; got++; }
static void nap(int ms) { struct timespec t = { 0, ms * 1000000L }; nanosleep(&t, NULL); }
static void setsig(int sig, void (*fn)(int), int flags) { struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_handler = fn; sa.sa_flags = flags; sigemptyset(&sa.sa_mask); if (sigaction(sig, &sa, NULL)) fail(1, "sigaction"); }

int main(void) {
    /* 1. read() on an empty pipe without SA_RESTART: signal interrupts it -> -1 EINTR */
    int p[2]; if (pipe(p)) fail(2, "pipe"); fflush(stdout);
    setsig(SIGUSR1, h, 0); got = 0;
    pid_t me = getpid(), c = fork();
    if (c == 0) { nap(60); kill(me, SIGUSR1); nap(60); write(p[1], "x", 1); _exit(0); }
    char ch; errno = 0; int r = read(p[0], &ch, 1);
    if (r != -1 || errno != EINTR) { printf("r=%d errno=%d\n", r, errno); fail(3, "read must fail with EINTR"); }
    if (got != 1) fail(4, "handler must have run");
    if (read(p[0], &ch, 1) != 1 || ch != 'x') fail(5, "data arrives afterwards");
    waitpid(c, NULL, 0);
    /* 2. same with SA_RESTART: read() is restarted transparently and returns the data */
    setsig(SIGUSR1, h, SA_RESTART); got = 0; fflush(stdout);
    c = fork();
    if (c == 0) { nap(60); kill(me, SIGUSR1); nap(60); write(p[1], "y", 1); _exit(0); }
    errno = 0; r = read(p[0], &ch, 1);
    if (r != 1 || ch != 'y') { printf("r=%d errno=%d\n", r, errno); fail(6, "SA_RESTART read must restart and return data"); }
    if (got != 1) fail(7, "handler must have run once");
    waitpid(c, NULL, 0);
    /* 3. wait4 without SA_RESTART -> EINTR, then the child is still reapable */
    setsig(SIGUSR1, h, 0); got = 0; fflush(stdout);
    pid_t slow = fork();
    if (slow == 0) { nap(250); _exit(7); }
    pid_t poker = fork();
    if (poker == 0) { nap(60); kill(me, SIGUSR1); _exit(0); }
    int st = 0; errno = 0; r = waitpid(slow, &st, 0);
    if (r != -1 || errno != EINTR) { printf("r=%d errno=%d\n", r, errno); fail(8, "wait4 must fail with EINTR"); }
    if (got != 1) fail(9, "handler ran for wait4");
    if (waitpid(slow, &st, 0) != slow || !WIFEXITED(st) || WEXITSTATUS(st) != 7) fail(10, "slow child reaped after EINTR");
    waitpid(poker, NULL, 0);
    /* 4. wait4 with SA_RESTART restarts and returns the child's status */
    setsig(SIGUSR1, h, SA_RESTART); got = 0; fflush(stdout);
    slow = fork(); if (slow == 0) { nap(250); _exit(9); }
    poker = fork(); if (poker == 0) { nap(60); kill(me, SIGUSR1); _exit(0); }
    r = waitpid(slow, &st, 0);
    if (r != slow || !WIFEXITED(st) || WEXITSTATUS(st) != 9) { printf("r=%d errno=%d\n", r, errno); fail(11, "SA_RESTART wait4 must restart"); }
    if (got != 1) fail(12, "handler ran once for restarted wait4");
    waitpid(poker, NULL, 0);
    /* 5. SIGPIPE: handler installed -> handler runs and write returns EPIPE */
    int q[2]; if (pipe(q)) fail(13, "pipe"); close(q[0]);
    setsig(SIGPIPE, h, 0); got = 0; errno = 0;
    if (write(q[1], "z", 1) != -1 || errno != EPIPE) fail(14, "write to widowed pipe must give EPIPE");
    if (got != 1) fail(15, "SIGPIPE handler must run");
    /* 6. SIGPIPE ignored -> only EPIPE */
    signal(SIGPIPE, SIG_IGN); got = 0; errno = 0;
    if (write(q[1], "z", 1) != -1 || errno != EPIPE) fail(16, "ignored SIGPIPE still gives EPIPE");
    if (got != 0) fail(17, "no handler call when ignored");
    /* 7. SIGPIPE default: child is killed by signal 13 */
    fflush(stdout); c = fork();
    if (c == 0) { signal(SIGPIPE, SIG_DFL); int z[2]; if (pipe(z)) _exit(1); close(z[0]); write(z[1], "z", 1); _exit(2); }
    if (waitpid(c, &st, 0) != c || !WIFSIGNALED(st) || WTERMSIG(st) != SIGPIPE) { printf("st=%x\n", st); fail(18, "default SIGPIPE must kill the writer"); }
    /* 8. MAP_SHARED|MAP_ANONYMOUS stays shared across fork (a private page would be COW-copied) */
    volatile int *sh = mmap(NULL, 8192, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (sh == MAP_FAILED) fail(19, "mmap shared anon");
    sh[0] = 1; sh[1] = 0; fflush(stdout);
    c = fork();
    if (c == 0) { sh[0] = 111; sh[1] = 222; _exit(0); }
    waitpid(c, NULL, 0);
    if (sh[0] != 111 || sh[1] != 222) { printf("sh=%d,%d\n", sh[0], sh[1]); fail(20, "child write to MAP_SHARED must be visible to parent"); }
    /* private anonymous memory must still be COW-isolated */
    volatile int *pv = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); pv[0] = 5; fflush(stdout);
    c = fork(); if (c == 0) { pv[0] = 99; _exit(0); } waitpid(c, NULL, 0);
    if (pv[0] != 5) fail(21, "MAP_PRIVATE must stay private");
    /* 9. futex without FUTEX_PRIVATE_FLAG works between processes through shared memory */
    sh[0] = 0; sh[1] = 0; fflush(stdout);
    c = fork();
    if (c == 0) { while (sh[0] == 0) syscall(SYS_futex, (int *)&sh[0], FUTEX_WAIT, 0, NULL, NULL, 0); sh[1] = 7; _exit(0); }
    nap(80); sh[0] = 1; syscall(SYS_futex, (int *)&sh[0], FUTEX_WAKE, 1, NULL, NULL, 0);
    if (waitpid(c, &st, 0) != c || sh[1] != 7) fail(22, "shared futex wake across processes");
    /* 10. vfork: parent is suspended until the child exits */
    { struct timespec t0, t1; clock_gettime(CLOCK_MONOTONIC, &t0); fflush(stdout);
      pid_t v = vfork();
      if (v == 0) { nap(120); _exit(5); }
      clock_gettime(CLOCK_MONOTONIC, &t1);
      long ms = (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
      if (ms < 100) { printf("ms=%ld\n", ms); fail(23, "vfork parent must wait for the child"); }
      if (waitpid(v, &st, 0) != v || !WIFEXITED(st) || WEXITSTATUS(st) != 5) fail(24, "vfork child status"); }
    /* 11. posix_spawn (clone CLONE_VM|CLONE_VFORK) runs a program and the parent can reap it */
    { pid_t sp; char *av[] = { "lxhello", NULL }; fflush(stdout);
      int e = posix_spawn(&sp, "/lxhello", NULL, NULL, av, environ);
      if (e) { printf("posix_spawn=%d\n", e); fail(25, "posix_spawn"); }
      if (waitpid(sp, &st, 0) != sp || !WIFEXITED(st) || WEXITSTATUS(st) != 42) { printf("st=%x\n", st); fail(26, "spawned lxhello must exit 42"); } }
    printf("lxabi OK\n");
    return 42;
}
