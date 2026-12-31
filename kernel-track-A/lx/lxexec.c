/* Linux compat stage 2: execve() through fork+exec, argv/envp, fd inheritance across exec, signals seen by wait4. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/wait.h>
static int fail(int n, const char *m) { printf("lxexec FAIL %d: %s\n", n, m); exit(n); }
static int run(const char *path, char *const argv[], char *const envp[], int *st) {
    fflush(stdout);
    pid_t c = fork(); if (c < 0) return -1;
    if (c == 0) { execve(path, argv, envp); _exit(120 + (errno & 7)); }
    return waitpid(c, st, 0) == c ? 0 : -1;
}
int main(void) {
    int st;
    char *a1[] = { "lxhello", 0 }, *e0[] = { "PATH=/", 0 };
    if (run("/lxhello", a1, e0, &st) || !WIFEXITED(st) || WEXITSTATUS(st) != 42) { printf("st=%x\n", st); fail(1, "exec lxhello must exit 42"); }
    char *a2[] = { "lxargs", "a", "bb", 0 }, *e2[] = { "FOO=bar", "X=1", 0 };
    if (run("lxargs", a2, e2, &st) || !WIFEXITED(st) || WEXITSTATUS(st) != 3) { printf("st=%x\n", st); fail(2, "argv/envp did not reach the new image"); }
    if (run("/no/such/prog", a1, e0, &st) || !WIFEXITED(st) || WEXITSTATUS(st) != 120 + (ENOENT & 7)) { printf("st=%x\n", st); fail(3, "execve of a missing file must fail with ENOENT in the child"); }
    char *a4[] = { "lxsegv", 0 };
    if (run("lxsegv", a4, e0, &st) || !WIFSIGNALED(st) || WTERMSIG(st) != 11) { printf("st=%x\n", st); fail(4, "exec'd lxsegv must die with SIGSEGV"); }
    char *a5[] = { "lxabort", 0 };
    if (run("lxabort", a5, e0, &st) || !WIFSIGNALED(st) || WTERMSIG(st) != 6) { printf("st=%x\n", st); fail(5, "exec'd lxabort must die with SIGABRT"); }
    /* shell-style: stdout of the exec'd program goes through a pipe (dup2 survives execve) */
    int p[2]; if (pipe(p)) fail(6, "pipe");
    fflush(stdout);
    pid_t c = fork();
    if (c == 0) { close(p[0]); dup2(p[1], 1); close(p[1]); execve("lxargs", a2, e2); _exit(121); }
    close(p[1]);
    char buf[200]; int n = 0, r; while ((r = read(p[0], buf + n, sizeof buf - 1 - n)) > 0) n += r; buf[n] = 0; close(p[0]);
    if (waitpid(c, &st, 0) != c || WEXITSTATUS(st) != 3) fail(7, "piped exec child status");
    if (!strstr(buf, "argc=3") || !strstr(buf, "FOO=bar")) { printf("got: %s\n", buf); fail(8, "output through the pipe"); }
    /* O_CLOEXEC descriptor must NOT survive exec; a plain one must */
    int keep = open("/dev/null", O_WRONLY), gone = open("/dev/null", O_WRONLY | O_CLOEXEC);
    if (keep < 0 || gone < 0) fail(9, "open");
    fflush(stdout);
    c = fork();
    if (c == 0) { execve("lxargs", a2, e2); _exit(121); }
    waitpid(c, &st, 0);
    if (fcntl(keep, F_GETFD) & FD_CLOEXEC) fail(10, "plain fd carries FD_CLOEXEC");
    if (!(fcntl(gone, F_GETFD) & FD_CLOEXEC)) fail(11, "O_CLOEXEC lost");
    printf("lxexec OK\n");
    return 42;
}
