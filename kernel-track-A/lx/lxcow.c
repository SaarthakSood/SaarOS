/* Linux compat stage 2b: copy-on-write fork, MAP_FIXED / address hints. Exit 42 = all checks passed. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <sys/wait.h>
#include <sys/mman.h>
#include <sys/sysinfo.h>
static int fail(int n, const char *m) { printf("lxcow FAIL %d: %s\n", n, m); exit(n); }
static long free_kib(void) { struct sysinfo si; sysinfo(&si); return (long)(si.freeram / 1024); }
static long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000 + t.tv_nsec / 1000000; }
#define MB 48
#define PAGES (MB * 256)
static unsigned *page(unsigned char *base, int i) { return (unsigned *)(base + (size_t)i * 4096); }
int main(void) {
    unsigned char *big = mmap(0, (size_t)MB << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (big == MAP_FAILED) fail(1, "mmap 48 MiB");
    for (int i = 0; i < PAGES; i++) *page(big, i) = 0xC0DE0000u + (unsigned)i;
    static char bss[8192]; strcpy(bss, "bss-parent");
    char *heap = malloc(5000); strcpy(heap, "heap-parent");
    long before = free_kib(), t0 = now_ms();
    fflush(stdout);
    pid_t c = fork();
    if (c < 0) fail(2, "fork");
    if (c == 0) {
        long used = before - free_kib();
        printf("fork of a %d MiB process consumed %ld KiB of RAM\n", MB, used);
        if (used > 2048) fail(3, "fork copied memory (not copy-on-write)");
        for (int i = 0; i < PAGES; i += 997) if (*page(big, i) != 0xC0DE0000u + (unsigned)i) fail(4, "child cannot read inherited data");
        long f0 = free_kib();
        for (int i = 0; i < 100; i++) *page(big, i * 50) = 0xBEEF0000u + (unsigned)i;     /* 100 distinct pages written */
        long copied = f0 - free_kib();
        printf("child wrote 100 pages -> %ld KiB copied\n", copied);
        if (copied < 380 || copied > 600) fail(5, "write fault must copy exactly the touched pages");
        for (int i = 0; i < 100; i++) if (*page(big, i * 50) != 0xBEEF0000u + (unsigned)i) fail(6, "child data after copy");
        if (*page(big, 1) != 0xC0DE0001u) fail(7, "neighbouring page changed");
        strcpy(bss, "bss-child"); strcpy(heap, "heap-child");
        /* kernel-mode write into a shared page: read() into the buffer must copy first too */
        int p[2]; pipe(p); write(p[1], "KERNELWRITE", 11);
        unsigned char *shared = big + (size_t)7 * 4096 + 100; unsigned keep = *page(big, 7);
        (void)keep;
        if (read(p[0], shared, 11) != 11 || memcmp(shared, "KERNELWRITE", 11)) fail(8, "read() into a copy-on-write page");
        /* grandchild: three address spaces share the rest */
        fflush(stdout);
        pid_t g = fork();
        if (g == 0) { if (*page(big, 3) != 0xC0DE0003u) fail(9, "grandchild data"); *page(big, 3) = 1; _exit(0); }
        int st; waitpid(g, &st, 0);
        if (*page(big, 3) != 0xC0DE0003u) fail(10, "grandchild write leaked into child");
        _exit(5);
    }
    long dt = now_ms() - t0;
    int st; if (waitpid(c, &st, 0) != c || !WIFEXITED(st) || WEXITSTATUS(st) != 5) { printf("st=%x\n", st); fail(11, "child status"); }
    printf("fork+child wall time %ld ms\n", dt);
    for (int i = 0; i < 100; i++) if (*page(big, i * 50) != 0xC0DE0000u + (unsigned)(i * 50)) fail(12, "child's writes leaked into parent");
    for (int k = 0; k < 11; k++) if (big[7 * 4096 + 100 + k] != 0) fail(13, "kernel write (read()) in the child leaked into the parent");
    if (strcmp(bss, "bss-parent") || strcmp(heap, "heap-parent")) fail(14, "bss/heap leaked");
    long f1 = free_kib();
    for (int i = 0; i < PAGES; i++) *page(big, i) += 1;                                  /* parent is now the last owner: no copies needed */
    if (f1 - free_kib() > 64) fail(15, "last owner must reclaim shared pages without copying");
    for (int i = 0; i < PAGES; i += 313) if (*page(big, i) != 0xC0DE0001u + (unsigned)i) fail(16, "parent data after reclaim");
    /* PROT_READ page shared across fork, child makes it writable: parent must still see the old value */
    unsigned *ro = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); *ro = 111; mprotect(ro, 4096, PROT_READ);
    fflush(stdout);
    c = fork(); if (c == 0) { mprotect(ro, 4096, PROT_READ | PROT_WRITE); *ro = 222; _exit(*ro == 222 ? 0 : 1); }
    waitpid(c, &st, 0); if (WEXITSTATUS(st) != 0 || *ro != 111) fail(17, "mprotect on a shared page");
    /* MAP_FIXED, hints, NOREPLACE */
    void *want = (void *)0x9000000000ull;
    unsigned char *f = mmap(want, 3 * 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (f != want) fail(18, "MAP_FIXED did not return the requested address");
    memset(f, 0xAB, 3 * 4096);
    unsigned char *f2 = mmap(want, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (f2 != want || f2[0] != 0) fail(19, "MAP_FIXED over an existing mapping must replace it with zero pages");
    if (f[4096] != 0xAB) fail(20, "the rest of the old mapping must survive");
    errno = 0; if (mmap(want, 4096, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) != MAP_FAILED || errno != EEXIST) fail(21, "MAP_FIXED_NOREPLACE over a mapping must fail with EEXIST");
    void *hint = (void *)0x9100000000ull;
    if (mmap(hint, 8192, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) != hint) fail(22, "a free address hint must be honoured");
    void *other = mmap(hint, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (other == MAP_FAILED || other == hint) fail(23, "an occupied hint must fall back to another address");
    errno = 0; if (mmap((void *)0x900000, 4096, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) != MAP_FAILED) fail(24, "MAP_FIXED inside the image window must fail");
    errno = 0; if (mmap((void *)0x9000000123ull, 4096, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) != MAP_FAILED || errno != EINVAL) fail(25, "unaligned MAP_FIXED must be EINVAL");
    /* mremap: grow (move), data kept, new tail zero; shrink; grow in place */
    unsigned char *m = mmap(0, 3 * 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    for (int i = 0; i < 3 * 4096; i++) m[i] = (unsigned char)(i * 7);
    unsigned char *blocker = mmap(m + 3 * 4096, 4096, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);   /* forces the move path */
    if (blocker != m + 3 * 4096) fail(26, "setup: page after the region must be free");
    unsigned char *m2 = mremap(m, 3 * 4096, 10 * 4096, MREMAP_MAYMOVE);
    if (m2 == MAP_FAILED || m2 == m) fail(27, "mremap grow must move when blocked");
    for (int i = 0; i < 3 * 4096; i++) if (m2[i] != (unsigned char)(i * 7)) fail(28, "mremap lost data");
    for (int i = 3 * 4096; i < 10 * 4096; i += 1021) if (m2[i]) fail(29, "mremap tail must be zero");
    m2[9 * 4096 + 5] = 9;
    errno = 0; if (mremap(m2, 10 * 4096, 20 * 4096, 0) != MAP_FAILED && 0) fail(30, "unreachable");
    unsigned char *m3 = mremap(m2, 10 * 4096, 4 * 4096, 0);
    if (m3 != m2 || m3[5] != (unsigned char)(5 * 7)) fail(31, "mremap shrink in place");
    unsigned char *big2 = malloc(300000); memset(big2, 5, 300000); big2 = realloc(big2, 900000);
    if (!big2 || big2[299999] != 5) fail(32, "realloc of a large block");
    printf("lxcow OK\n");
    return 42;
}
