/* Linux compat stage 2: pipes between two live processes (blocking both ways), dup2, EPIPE, O_NONBLOCK. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/wait.h>
#include <signal.h>
static int fail(int n, const char *m) { printf("lxpipe FAIL %d: %s\n", n, m); exit(n); }
#define N 30000
int main(void) {
    int p[2]; if (pipe(p)) fail(1, "pipe");
    fflush(stdout);
    pid_t c = fork();
    if (c == 0) {                                              /* writer: 30000 bytes through a 4096-byte pipe forces many block/wake cycles */
        close(p[0]); unsigned char buf[1000]; unsigned x = 1; int sent = 0;
        while (sent < N) { int k = N - sent < 1000 ? N - sent : 1000; for (int i = 0; i < k; i++) { x = x * 1103515245u + 12345u; buf[i] = (unsigned char)(x >> 16); }
                           int w = write(p[1], buf, k); if (w != k) _exit(50); sent += k; }
        _exit(0);
    }
    close(p[1]);
    unsigned char rb[777]; unsigned x = 1; int got = 0, r;
    while ((r = read(p[0], rb, sizeof rb)) > 0) for (int i = 0; i < r; i++) { x = x * 1103515245u + 12345u; if (rb[i] != (unsigned char)(x >> 16)) fail(2, "pipe data corrupted"); got++; }
    if (r < 0) fail(3, "read error");
    if (got != N) { printf("got %d\n", got); fail(4, "short transfer"); }
    int st; if (waitpid(c, &st, 0) != c || !WIFEXITED(st) || WEXITSTATUS(st) != 0) fail(5, "writer status");
    close(p[0]);
    /* ping-pong over two pipes: strict alternation proves both processes are really scheduled in turn */
    int a[2], b[2]; if (pipe(a) || pipe(b)) fail(6, "pipe2");
    fflush(stdout);
    c = fork();
    if (c == 0) { close(a[1]); close(b[0]); char ch; for (int i = 0; i < 200; i++) { if (read(a[0], &ch, 1) != 1) _exit(60); ch++; if (write(b[1], &ch, 1) != 1) _exit(61); } _exit(0); }
    close(a[0]); close(b[1]);
    for (int i = 0; i < 200; i++) { char ch = (char)i, back; if (write(a[1], &ch, 1) != 1) fail(7, "ping"); if (read(b[0], &back, 1) != 1 || back != (char)(i + 1)) fail(8, "pong"); }
    if (waitpid(c, &st, 0) != c || WEXITSTATUS(st) != 0) fail(9, "pingpong child");
    signal(SIGPIPE, SIG_IGN);                                  /* real Linux: default SIGPIPE would kill us before we see EPIPE */
    /* EPIPE: no reader left */
    close(a[0]);
    errno = 0; if (write(a[1], "x", 1) != -1 || errno != EPIPE) fail(10, "write with no reader must give EPIPE");
    /* EOF: no writer left */
    close(b[1]); char z; if (read(b[0], &z, 1) != 0) fail(11, "read with no writer must give EOF");
    /* non-blocking */
    int q[2]; if (pipe2(q, O_NONBLOCK)) fail(12, "pipe2");
    errno = 0; if (read(q[0], &z, 1) != -1 || errno != EAGAIN) fail(13, "empty nonblocking read must be EAGAIN");
    /* dup2 shares the open file description */
    int d = dup(q[1]); if (d < 0 || d == q[1]) fail(14, "dup");
    if (write(d, "k", 1) != 1 || read(q[0], &z, 1) != 1 || z != 'k') fail(15, "dup'd write end");
    printf("lxpipe OK\n");
    return 42;
}
