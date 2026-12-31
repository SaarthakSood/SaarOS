/* Linux compat stage 3: threads (clone CLONE_THREAD), futex-based mutex/condvar, TLS, thread faults, exit_group. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <pthread.h>
#include <sys/wait.h>
#include <sys/syscall.h>
static int fail(int n, const char *m) { printf("lxthread FAIL %d: %s\n", n, m); fflush(stdout); _exit(n); }
static unsigned long ms_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000ul + t.tv_nsec / 1000000; }

static void *ret_arg(void *a) { return (void *)((long)a * 2); }
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER; static long counter;
static void *incr(void *a) { (void)a; for (int i = 0; i < 5000; i++) { pthread_mutex_lock(&mu); counter++; pthread_mutex_unlock(&mu); } return NULL; }
static __thread int tls_val; static int tls_seen[8], tids[8];
static void *tls_fn(void *a) { long i = (long)a; tls_val = 1000 + (int)i; for (int k = 0; k < 20; k++) sched_yield(); tls_seen[i] = tls_val; tids[i] = (int)syscall(SYS_gettid); return NULL; }
static pthread_mutex_t cm = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t cv = PTHREAD_COND_INITIALIZER; static int q[4], qn, done_flag; static long consumed;
static void *producer(void *a) { (void)a; for (int i = 1; i <= 200; i++) { pthread_mutex_lock(&cm); while (qn == 4) pthread_cond_wait(&cv, &cm); q[qn++] = i; pthread_cond_broadcast(&cv); pthread_mutex_unlock(&cm); }
    pthread_mutex_lock(&cm); done_flag = 1; pthread_cond_broadcast(&cv); pthread_mutex_unlock(&cm); return NULL; }
static void *consumer(void *a) { (void)a; for (;;) { pthread_mutex_lock(&cm); while (!qn && !done_flag) pthread_cond_wait(&cv, &cm);
    if (!qn && done_flag) { pthread_mutex_unlock(&cm); return NULL; } consumed += q[--qn]; pthread_cond_broadcast(&cv); pthread_mutex_unlock(&cm); } }
static volatile int shared_flag; static int pfd[2];
static void *writer_thr(void *a) { (void)a; shared_flag = 77; (void)!write(pfd[1], "thr", 3); return NULL; }
static void *exiter(void *a) { (void)a; pthread_exit((void *)123); }
static void *sleeper(void *a) { (void)a; struct timespec t = { 0, 100 * 1000000 }; nanosleep(&t, NULL); return NULL; }
static volatile int det_done; static void *detached_fn(void *a) { (void)a; det_done = 1; return NULL; }
static void *segv_thr(void *a) { (void)a; *(volatile int *)0 = 1; return NULL; }
static void *exitgrp_thr(void *a) { (void)a; exit(7); return NULL; }

int main(void) {
    pthread_t t; void *rv;
    if (pthread_create(&t, NULL, ret_arg, (void *)21)) fail(1, "pthread_create");
    if (pthread_join(t, &rv) || (long)rv != 42) fail(2, "join return value");
    pthread_t th[8];
    for (int i = 0; i < 8; i++) if (pthread_create(&th[i], NULL, incr, NULL)) fail(3, "create 8");
    for (int i = 0; i < 8; i++) pthread_join(th[i], NULL);
    if (counter != 40000) { printf("counter=%ld\n", counter); fail(4, "mutex counter != 40000"); }
    tls_val = 5;
    for (long i = 0; i < 8; i++) pthread_create(&th[i], NULL, tls_fn, (void *)i);
    for (int i = 0; i < 8; i++) pthread_join(th[i], NULL);
    for (int i = 0; i < 8; i++) { if (tls_seen[i] != 1000 + i) fail(5, "TLS value wrong/shared"); for (int j = 0; j < i; j++) if (tids[i] == tids[j]) fail(6, "tids not distinct"); if (tids[i] == getpid()) fail(7, "thread tid == pid"); }
    if (tls_val != 5) fail(8, "main TLS clobbered");
    pthread_t p, c1, c2;
    pthread_create(&c1, NULL, consumer, NULL); pthread_create(&c2, NULL, consumer, NULL); pthread_create(&p, NULL, producer, NULL);
    pthread_join(p, NULL); pthread_join(c1, NULL); pthread_join(c2, NULL);
    if (consumed != 200 * 201 / 2) { printf("consumed=%ld\n", consumed); fail(9, "condvar producer/consumer sum"); }
    { pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER; pthread_cond_t c = PTHREAD_COND_INITIALIZER; struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
      ts.tv_nsec += 150 * 1000000; if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
      unsigned long t0 = ms_now(); pthread_mutex_lock(&m); int r = pthread_cond_timedwait(&c, &m, &ts); pthread_mutex_unlock(&m); unsigned long dt = ms_now() - t0;
      if (r != ETIMEDOUT) fail(10, "timedwait did not time out"); if (dt < 100 || dt > 400) { printf("dt=%lu\n", dt); fail(11, "timedwait duration"); } }
    if (pipe(pfd)) fail(12, "pipe");
    pthread_create(&t, NULL, writer_thr, NULL); pthread_join(t, NULL);
    char b[4] = {0}; if (read(pfd[0], b, 3) != 3 || strcmp(b, "thr") || shared_flag != 77) fail(13, "shared memory / shared fd table");
    pthread_create(&t, NULL, exiter, NULL); pthread_join(t, &rv); if ((long)rv != 123) fail(14, "pthread_exit value");
    { unsigned long t0 = ms_now(); for (int i = 0; i < 4; i++) pthread_create(&th[i], NULL, sleeper, NULL); for (int i = 0; i < 4; i++) pthread_join(th[i], NULL);
      unsigned long dt = ms_now() - t0; if (dt < 90 || dt > 250) { printf("dt=%lu\n", dt); fail(15, "4 sleepers did not overlap"); } }
    { pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED); pthread_create(&t, &at, detached_fn, NULL);
      for (int i = 0; i < 100 && !det_done; i++) sched_yield(); if (!det_done) fail(16, "detached thread did not run"); }
    for (int round = 0; round < 40; round++) { pthread_create(&t, NULL, ret_arg, (void *)1); pthread_join(t, NULL); }   /* thread slots + stacks are recycled */
    fflush(stdout);
    pid_t k = fork();
    if (k == 0) { pthread_t s; pthread_create(&s, NULL, segv_thr, NULL); pthread_join(s, NULL); _exit(0); }
    int st; waitpid(k, &st, 0); if (!WIFSIGNALED(st) || WTERMSIG(st) != SIGSEGV) { printf("st=%x\n", st); fail(17, "fault in a thread must kill the whole process with SIGSEGV"); }
    k = fork();
    if (k == 0) { pthread_t s; pthread_create(&s, NULL, exitgrp_thr, NULL); for (;;) sched_yield(); }
    waitpid(k, &st, 0); if (!WIFEXITED(st) || WEXITSTATUS(st) != 7) { printf("st=%x\n", st); fail(18, "exit() from a thread ends the process with its status"); }
    k = fork();
    if (k == 0) { pthread_t s; pthread_create(&s, NULL, ret_arg, (void *)3); pthread_join(s, NULL); _exit(9); }   /* fork after threads existed */
    waitpid(k, &st, 0); if (!WIFEXITED(st) || WEXITSTATUS(st) != 9) fail(19, "fork after threads");
    printf("lxthread OK\n"); fflush(stdout);
    return 42;
}
