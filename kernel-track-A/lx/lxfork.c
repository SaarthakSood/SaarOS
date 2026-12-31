/* Linux compat stage 2: fork() + wait4() + address-space isolation. Exit 42 = all checks passed, 1..N = first failure. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/wait.h>
#include <sys/mman.h>
static int g = 5;
static int fail(int n, const char *m) { printf("lxfork FAIL %d: %s\n", n, m); exit(n); }
int main(void) {
    int ppid_self = getpid();
    if (ppid_self != 1) fail(1, "first process should be pid 1");
    char *heap = malloc(64); strcpy(heap, "parent-heap");
    int *map = mmap(0, 8192, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); map[0] = 123; map[1023] = 456;
    int stackv = 77;
    fflush(stdout);
    pid_t c = fork();
    if (c < 0) fail(2, "fork failed");
    if (c == 0) {                                              /* ---- child ---- */
        if (getpid() == ppid_self) fail(3, "child must have its own pid");
        if (getppid() != ppid_self) fail(4, "child ppid");
        if (g != 5 || strcmp(heap, "parent-heap") || map[0] != 123 || map[1023] != 456 || stackv != 77) fail(5, "child did not inherit memory");
        usleep(30000);                                         /* give the parent time to scribble over ITS copy */
        if (g != 5 || strcmp(heap, "parent-heap") || map[0] != 123 || stackv != 77) fail(6, "parent's writes leaked into the child");
        g = 99; strcpy(heap, "child-heap"); map[0] = -1; stackv = -2;
        printf("child pid=%d ppid=%d ok\n", getpid(), getppid());
        _exit(7);
    }
    g = 11; strcpy(heap, "parent-new"); map[0] = 555; stackv = 33;   /* parent writes right after fork */
    int st = 0; pid_t w = waitpid(c, &st, 0);
    if (w != c) fail(7, "wait4 returned the wrong pid");
    if (!WIFEXITED(st) || WEXITSTATUS(st) != 7) { printf("status=%x\n", st); fail(8, "wait4 status of child (exit 7)"); }
    if (g != 11 || strcmp(heap, "parent-new") || map[0] != 555 || map[1023] != 456 || stackv != 33) fail(9, "child's writes leaked into the parent");
    errno = 0; if (waitpid(-1, &st, 0) != -1 || errno != ECHILD) fail(10, "wait4 without children must fail with ECHILD");
    /* many children, reaped with wait4(-1) */
    int sum = 0, seen[6] = {0};
    for (int i = 1; i <= 5; i++) { fflush(stdout); pid_t k = fork(); if (k < 0) fail(11, "fork loop"); if (k == 0) _exit(i * 3); }
    for (int i = 0; i < 5; i++) {
        pid_t k = wait(&st); if (k <= 0 || !WIFEXITED(st)) fail(12, "wait(-1) loop");
        int code = WEXITSTATUS(st); sum += code; if (code % 3 || code / 3 < 1 || code / 3 > 5 || seen[code / 3]++) fail(13, "child exit codes");
    }
    if (sum != 45) fail(14, "sum of child exit codes");
    if (wait(&st) != -1 || errno != ECHILD) fail(15, "all children reaped");
    /* WNOHANG with a live child */
    fflush(stdout);
    pid_t s = fork(); if (s == 0) { usleep(60000); _exit(9); }
    if (waitpid(s, &st, WNOHANG) != 0) fail(16, "WNOHANG on a running child must return 0");
    if (waitpid(s, &st, 0) != s || WEXITSTATUS(st) != 9) fail(17, "blocking wait4 after WNOHANG");
    printf("lxfork OK\n");
    return 42;
}
