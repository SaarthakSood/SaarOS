/* Linux compat stage-1 conformance program: plain musl, static. Exit 42 = everything passed, 1..N = first failing step. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <math.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <sys/random.h>
#include <sys/syscall.h>

static int fail(int n, const char *m) { printf("lx FAIL %d: %s\n", n, m); exit(n); }
static int cmp_int(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }

int main(int argc, char **argv, char **envp) {
    printf("hello from musl on SaarOS: argc=%d argv0=%s\n", argc, argv[0]);
    if (argc != 1) fail(1, "argc");
    int has_path = 0; for (char **e = envp; *e; e++) if (!strncmp(*e, "PATH=", 5)) has_path = 1;
    if (!has_path) fail(2, "envp");

    char *p = malloc(100000); if (!p) fail(3, "malloc 100k");
    memset(p, 0xA5, 100000); for (int i = 0; i < 100000; i++) if ((unsigned char)p[i] != 0xA5) fail(3, "malloc data");
    free(p);
    char *q = malloc(3 << 20); if (!q) fail(4, "malloc 3M (mmap path)");
    q[0] = 1; q[(3 << 20) - 1] = 2; if (q[0] != 1 || q[(3 << 20) - 1] != 2) fail(4, "mmap data");
    free(q);

    unsigned char *m = mmap(0, 1 << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (m == MAP_FAILED) fail(5, "mmap");
    if (m[12345] != 0) fail(5, "mmap not zero"); m[12345] = 9;
    if (mprotect(m, 4096, PROT_READ) != 0) fail(5, "mprotect");
    if (munmap(m, 1 << 20) != 0) fail(5, "munmap");

    int fd = open("/tmp/lx.txt", O_RDWR | O_CREAT | O_TRUNC, 0644); if (fd < 0) fail(6, "open create");
    if (write(fd, "linux-on-saaros", 15) != 15) fail(6, "write");
    struct stat st; if (fstat(fd, &st) != 0 || st.st_size != 15 || !S_ISREG(st.st_mode)) fail(6, "fstat");
    if (lseek(fd, 6, SEEK_SET) != 6) fail(6, "lseek");
    char rb[16] = {0}; if (read(fd, rb, 9) != 9 || memcmp(rb, "on-saaros", 9)) fail(6, "read back");
    close(fd);
    FILE *f = fopen("/tmp/lx.txt", "r"); if (!f) fail(7, "fopen");
    char line[40]; if (!fgets(line, sizeof line, f) || strcmp(line, "linux-on-saaros")) fail(7, "fgets"); fclose(f);
    if (stat("/tmp/lx.txt", &st) != 0 || st.st_size != 15) fail(7, "stat");
    if (unlink("/tmp/lx.txt") != 0) fail(7, "unlink");
    if (open("/tmp/lx.txt", O_RDONLY) >= 0 || errno != ENOENT) fail(8, "errno ENOENT");

    struct utsname u; if (uname(&u) != 0 || strcmp(u.sysname, "Linux") || strcmp(u.machine, "x86_64")) fail(9, "uname");

    struct timespec a, b; clock_gettime(CLOCK_MONOTONIC, &a); usleep(50000); clock_gettime(CLOCK_MONOTONIC, &b);
    long dms = (b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000;
    if (dms < 30 || dms > 500) { printf("sleep took %ld ms\n", dms); fail(10, "monotonic clock / nanosleep"); }

    unsigned char rnd[16] = {0}; if (getrandom(rnd, 16, 0) != 16) fail(11, "getrandom");
    int nz = 0; for (int i = 0; i < 16; i++) nz |= rnd[i]; if (!nz) fail(11, "getrandom all zero");
    errno = 0; if (getrandom(rnd, sizeof rnd, 4) != -1 || errno != EINVAL) fail(18, "getrandom rejects unsupported flags");
    int rfd = open("/dev/urandom", O_RDONLY); if (rfd < 0) fail(19, "/dev/urandom open");
    memset(rnd, 0, sizeof rnd); if (read(rfd, rnd, sizeof rnd) != sizeof rnd) fail(19, "/dev/urandom read"); close(rfd);
    nz = 0; for (int i = 0; i < 16; i++) nz |= rnd[i]; if (!nz) fail(19, "/dev/urandom all zero");

    volatile double x = 1.5; x = x * 2.0 + sqrt(16.0); char fb[32]; snprintf(fb, sizeof fb, "%.2f", x);   /* SSE + printf float */
    if (strcmp(fb, "7.00")) { printf("float: %s\n", fb); fail(12, "floating point"); }

    int arr[] = { 5, 3, 9, 1, 7 }; qsort(arr, 5, sizeof(int), cmp_int); if (arr[0] != 1 || arr[4] != 9) fail(13, "qsort");
    if (strtol("-12345", 0, 10) != -12345) fail(13, "strtol");
    if (getpid() < 1) fail(14, "getpid");
    long rr = syscall(9999); if (rr != -1 || errno != ENOSYS) fail(15, "unknown syscall must be ENOSYS");
    if (isatty(1) != 1) fail(16, "stdout should look like a terminal");
    if (open("/dev/null", O_WRONLY) < 0) fail(17, "/dev/null");

    printf("lx OK\n");
    return 42;
}
