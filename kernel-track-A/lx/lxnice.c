/* Linux compat: setpriority/getpriority + fair-share scheduling. Two busy children (nice 0 and nice 10) spin for the same wall time and report
 * their CPU time (clock_gettime CLOCK_PROCESS_CPUTIME_ID);
 * the nice-0 child must get clearly more CPU (weights 1024:110 ~ 9x). Exit 42 = pass, 1..N = first failure.
 * Freestanding (raw syscalls) so it builds without musl: gcc -static -nostdlib, same layout as the other lx programs. */
typedef unsigned long u64;
static long sc(long n, long a, long b, long c) { long r; __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c) : "rcx", "r11", "memory"); return r; }
static void out(const char *s) { long n = 0; while (s[n]) n++; sc(1, 1, (long)s, n); }
static void num(u64 v) { char b[24]; int i = 23; b[i] = 0; do { b[--i] = '0' + v % 10; v /= 10; } while (v); out(b + i); }
static u64 now_ms(void) { u64 t[2]; sc(228, 1, (long)t, 0); return t[0] * 1000 + t[1] / 1000000; }
static void die(int code, const char *m) { out("lxnice FAIL: "); out(m); out("\n"); sc(231, code, 0, 0); }
static u64 cpu_ms(void) { u64 t[2]; sc(228, 2, (long)t, 0); return t[0] * 1000 + t[1] / 1000000; }      /* CLOCK_PROCESS_CPUTIME_ID: ticks the scheduler charged us */
static u64 spin(u64 ms) { u64 end = now_ms() + ms; while (now_ms() < end) { } return cpu_ms(); }   /* wall time in, CPU time out */
void _start(void) {
    long p = sc(140, 0, 0, 0);
    if (p != 20) die(1, "getpriority(self) should be 20 (nice 0)");
    if (sc(141, 0, 0, 5) != 0 || sc(140, 0, 0, 0) != 15) die(2, "setpriority(5) / getpriority round trip");
    if (sc(141, 0, 0, 0) != 0 || sc(140, 0, 0, 0) != 20) die(3, "setpriority back to 0");
    if (sc(141, 3, 0, 0) >= 0) die(4, "unsupported 'which' must fail");
    if (sc(140, 0, 99999, 0) >= 0) die(5, "unknown pid must fail");
    int fds[2];
    if (sc(22, (long)fds, 0, 0) != 0) die(6, "pipe");
    for (int k = 0; k < 2; k++) {
        long c = sc(57, 0, 0, 0);
        if (c < 0) die(7, "fork");
        if (c == 0) {
            if (k == 1 && sc(141, 0, 0, 10) != 0) die(8, "child setpriority(10)");
            u64 r[2] = { (u64)k, spin(3000) };
            sc(1, fds[1], (long)r, sizeof r);
            sc(231, 0, 0, 0);
        }
    }
    u64 cnt[2] = { 0, 0 }, got[2];
    for (int i = 0; i < 2; i++) { if (sc(0, fds[0], (long)got, sizeof got) != (long)sizeof got || got[0] > 1) die(9, "read result"); cnt[got[0]] = got[1]; }
    int st; sc(61, -1, (long)&st, 0); sc(61, -1, (long)&st, 0);
    out("lxnice: nice0 cpu_ms="); num(cnt[0]); out("  nice10 cpu_ms="); num(cnt[1]); out("  ratio x10="); num(cnt[1] ? cnt[0] * 10 / cnt[1] : 9999); out("\n");
    if (cnt[1] == 0) die(10, "nice-10 child starved");
    if (cnt[0] < cnt[1] * 3) die(11, "nice 0 should get >3x the CPU of nice 10");
    out("lxnice OK\n");
    sc(231, 42, 0, 0);
}
