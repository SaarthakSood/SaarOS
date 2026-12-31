/* M2: dynamically linked glibc program: PT_INTERP, ld.so, libc.so.6, TLS, malloc, stdio, dlopen of a second .so */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dlfcn.h>
#include <errno.h>
#include <time.h>
#include <pthread.h>
static int fail(int n, const char *m) { printf("lxdyn FAIL %d: %s\n", n, m); exit(n); }
static __thread int tls_var = 11;
static void *thr(void *a) { (void)a; tls_var += 5; return (void *)(long)tls_var; }
static int cmp(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }
int main(int argc, char **argv, char **envp) {
    printf("lxdyn: hello from dynamic glibc, argc=%d\n", argc);
    if (argc < 1 || !argv[0] || !envp) fail(1, "argv/envp");
    char *m = malloc(100000); if (!m) fail(2, "malloc"); memset(m, 7, 100000); free(m);
    int v[] = { 5, 3, 9, 1 }; qsort(v, 4, sizeof v[0], cmp); if (v[0] != 1 || v[3] != 9) fail(3, "qsort");
    if (tls_var != 11) fail(4, "main thread TLS initial value");
    char buf[64]; snprintf(buf, sizeof buf, "%d-%s", 42, "x"); if (strcmp(buf, "42-x")) fail(5, "snprintf");
    struct timespec ts; if (clock_gettime(CLOCK_MONOTONIC, &ts)) fail(6, "clock_gettime");
    if (getpid() < 1) fail(7, "getpid");
    pthread_t t; if (pthread_create(&t, NULL, thr, NULL)) fail(8, "pthread_create"); void *rv; pthread_join(t, &rv);
    if ((long)rv != 16 || tls_var != 11) fail(9, "thread TLS isolation");
    void *h = dlopen("/lib/libplug.so", RTLD_NOW); if (!h) { printf("dlerror: %s\n", dlerror()); fail(10, "dlopen"); }
    int (*add)(int, int) = (int (*)(int, int))dlsym(h, "plug_add"); if (!add) { printf("dlerror: %s\n", dlerror()); fail(11, "dlsym plug_add"); }
    if (add(40, 2) != 42) fail(12, "plug_add result");
    int (*bump)(void) = (int (*)(void))dlsym(h, "plug_bump"); if (!bump || bump() != 1 || bump() != 2) fail(13, "plug_bump (data relocation in .so)");
    if (dlclose(h)) fail(14, "dlclose");
    if (dlopen("/lib/nonexistent.so", RTLD_NOW)) fail(15, "dlopen of a missing file must fail");
    printf("lxdyn OK\n");
    return 42;
}
