#include "kernel.h"
#include "elf_parser.h"
#include "system.h"
#include "proc.h"
#include "theme_engine.h"

/* Linux x86-64 binary compatibility, stage 1 (v8.13).
 * - Static ELF64 executables (ET_EXEC linked inside the 4 MiB user window, or static-PIE) are loaded from the kernel image or from a VFS file.
 * - Linux programs enter the kernel with the SYSCALL instruction (LSTAR -> syscall_entry in isr.S, which builds the normal trap frame and
 *   returns with iretq); native SaarOS apps keep using int 0x80. The two ABIs never mix: a process is one or the other.
 * - One process, one thread, no signals, no sockets yet. Anything not implemented returns -ENOSYS and is counted (see `lxsys`),
 *   so the missing-syscall list for the next target (a bigger libc program, later a browser) comes from real runs, not guesses. */

#define EPERM 1
#define ENOENT 2
#define EBADF 9
#define EAGAIN 11
#define EIO 5
#define ENOMEM 12
#define EACCES 13
#define EFAULT 14
#define EEXIST 17
#define ENODEV 19
#define ENOTDIR 20
#define EISDIR 21
#define EINVAL 22
#define ENFILE 23
#define ENOTTY 25
#define EFBIG 27
#define ENOSPC 28
#define ESPIPE 29
#define EROFS 30
#define ERANGE 34
#define EDEADLK 35
#define ENAMETOOLONG 36
#define ENOSYS 38
#define ENOTEMPTY 39
#define EAFNOSUPPORT 97
#define EINTR 4
#define ETIMEDOUT 110

#define STACK_RESERVE 0x40000ull            /* top 256 KiB of the window = process stack; brk may not grow into it */
#define EPIPE 32
#define ECHILD 10
#define ENOEXEC 8
#define ESRCH 3
#define E2BIG 7

enum { FT_FREE = 0, FT_CON, FT_VFS, FT_NULL, FT_ZERO, FT_RAND, FT_DIR, FT_PIPE_R, FT_PIPE_W, FT_MEM };   /* FT_MEM: read-only file embedded in the kernel image (initrd), path in lfd.path, offset in lfd.pos */
static bool embedded_find(const char *name, const uint8_t **s, const uint8_t **e);
typedef struct pipe { uint8_t buf[4096]; uint32_t r, w, n; int readers, writers; } pipe_t;
typedef struct lfd { uint8_t type; int vfd; int flags; int pos; char path[32]; int refs; pipe_t *pipe; } lfd_t;   /* open file description, shared by dup()/fork() */

static bool lx_ok_cpu, lx_active;
static inline proc_t *curp(void) { return proc_cur(); }
static bool lx_rdrand;
static char cap[2048]; static int cap_n;
static struct { uint32_t nr, hits; } miss[48]; static int nmiss;
static uint32_t lx_syscalls;

extern uint32_t enter_user(uint64_t entry, uint64_t user_rsp);
extern void syscall_entry(void);

static inline uint64_t rdmsr(uint32_t m) { uint32_t lo, hi; __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(m)); return ((uint64_t)hi << 32) | lo; }
static inline void wrmsr(uint32_t m, uint64_t v) { __asm__ volatile("wrmsr" : : "c"(m), "a"((uint32_t)v), "d"((uint32_t)(v >> 32))); }

void linux_init(void) {
    uint32_t a = 0x80000001u, b, c, d;
    __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    lx_ok_cpu = (d & (1u << 11)) != 0;                                   /* SYSCALL/SYSRET available in long mode */
    a = 1; __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    lx_rdrand = (c & (1u << 30)) != 0;                                    /* CPUID.01H:ECX.RDRAND */
    uint64_t cr0, cr4;
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0)); cr0 &= ~(1ull << 2); cr0 |= (1ull << 1);        /* EM = 0, MP = 1: user SSE/x87 allowed */
    __asm__ volatile("mov %0, %%cr0" : : "r"(cr0));
    cr0 |= (1ull << 16); __asm__ volatile("mov %0, %%cr0" : : "r"(cr0));                          /* WP: supervisor writes honour read-only (copy-on-write) pages */
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4)); cr4 |= (1ull << 9) | (1ull << 10);              /* OSFXSR | OSXMMEXCPT */
    __asm__ volatile("mov %0, %%cr4" : : "r"(cr4));
    __asm__ volatile("fninit");
    if (!lx_ok_cpu) return;
    wrmsr(0xC0000080, rdmsr(0xC0000080) | 1);                           /* EFER.SCE */
    wrmsr(0xC0000081, ((uint64_t)0x13 << 48) | ((uint64_t)0x08 << 32)); /* STAR: kernel CS 0x08 (we always return with iretq, so the SYSRET half is unused) */
    wrmsr(0xC0000082, (uint64_t)(uintptr_t)syscall_entry);              /* LSTAR */
    wrmsr(0xC0000084, 0x200 | 0x100 | 0x400);                           /* SFMASK: clear IF, TF, DF on entry */
}

/* ---------------------------------------------------------------- helpers */
static bool uok(uint64_t p, uint64_t len, bool w) {
    if (p >= USER_BASE && p + len >= p && p + len <= USER_BASE + USER_SIZE) return true;
    return vmm_user_ok(p, len, w);
}
static int ustr(uint64_t p, char *out, int max) {                       /* copy a user string; length, or -EFAULT / -ENAMETOOLONG */
    for (int i = 0; i < max; i++) {
        if (!uok(p + (uint64_t)i, 1, false)) return -EFAULT;
        out[i] = ((const char *)(uintptr_t)p)[i];
        if (!out[i]) return i;
    }
    return -ENAMETOOLONG;
}
/* RDRAND is the only entropy source currently exposed by this kernel. Never silently
 * downgrade Linux getrandom()/urandom to a TSC-seeded PRNG: browsers use this path
 * for TLS keys, cookies and other security-sensitive material. */
static bool secure_random_u64(uint64_t *out) {
    if (!lx_rdrand || !out) return false;
    for (int retry = 0; retry < 10; retry++) {
        unsigned char ok;
        uint64_t value;
        __asm__ volatile("rdrand %0; setc %1" : "=r"(value), "=qm"(ok));
        if (ok) { *out = value; return true; }
    }
    return false;
}
static int64_t secure_random_fill(uint8_t *dst, uint64_t len) {
    uint64_t done = 0;
    while (done < len) {
        uint64_t value;
        if (!secure_random_u64(&value)) return done ? (int64_t)done : -EIO;
        for (unsigned i = 0; i < 8 && done < len; i++, done++) dst[done] = (uint8_t)(value >> (i * 8));
    }
    return (int64_t)done;
}
bool linux_rng_secure_available(void) { return lx_rdrand; }
static int fs_errno(void) {
    switch (vfs_last_error()) {
    case FS_ERR_NOENT: return ENOENT;        case FS_ERR_EXIST: return EEXIST;      case FS_ERR_NOTDIR: return ENOTDIR;
    case FS_ERR_ISDIR: return EISDIR;        case FS_ERR_NOTEMPTY: return ENOTEMPTY; case FS_ERR_TABLE_FULL:
    case FS_ERR_NOSPC: return ENOSPC;        case FS_ERR_RO: return EROFS;          case FS_ERR_NAME: case FS_ERR_INVAL: return EINVAL;
    case FS_ERR_NAMELEN: return ENAMETOOLONG; case FS_ERR_TOOBIG: return EFBIG;     default: return ENOENT;
    }
}
/* Linux path -> SaarOS path. "/tmp/x" -> "ram/x" (RAM disk), "/x" and "x" -> SaarFS "x". Returns 0, or -errno. */
static int mkpath(uint64_t up, char *out, int *special) {
    char raw[96]; *special = FT_VFS;
    int n = ustr(up, raw, sizeof raw); if (n < 0) return n;
    if (!n) return -ENOENT;
    const char *s = raw;
    if (!strcmp(s, "/dev/null")) { *special = FT_NULL; return 0; }
    if (!strcmp(s, "/dev/zero")) { *special = FT_ZERO; return 0; }
    if (!strcmp(s, "/dev/urandom") || !strcmp(s, "/dev/random")) { *special = FT_RAND; return 0; }
    if (!strncmp(s, "/proc", 5) || !strncmp(s, "/sys", 4) || !strncmp(s, "/dev", 4) || !strncmp(s, "/etc", 4)) return -ENOENT;
    if (!strncmp(s, "/tmp/", 5)) { memcpy(out, "ram/", 4); s += 5; for (int i = 0; ; i++) { if (4 + i > 31) return -ENAMETOOLONG; out[4 + i] = s[i]; if (!s[i]) break; } return 0; }
    while (*s == '/') s++;
    while (s[0] == '.' && s[1] == '/') s += 2;
    if (!*s || !strcmp(s, ".")) { out[0] = 0; return 0; }               /* the root directory */
    size_t l = strlen(s); if (l > 31) return -ENAMETOOLONG;
    memcpy(out, s, l + 1);
    return 0;
}
static lfd_t *fd_get(uint64_t fd) { proc_t *p = curp(); return (p && fd < LX_MAXFD) ? p->grp->fds[fd] : NULL; }
static int64_t fd_install(const lfd_t *t, bool cloexec) {                /* lowest free descriptor, like Linux */
    proc_t *p = curp();
    for (int i = 0; i < LX_MAXFD; i++) {
        if (p->grp->fds[i]) continue;
        lfd_t *n = kmalloc(sizeof *n); if (!n) return -ENOMEM;
        *n = *t; n->refs = 1; p->grp->fds[i] = n;
        if (cloexec) p->grp->cloexec |= 1u << i; else p->grp->cloexec &= ~(1u << i);
        return i;
    }
    return -ENFILE;
}
static void lfd_put(lfd_t *f) {
    if (--f->refs > 0) return;
    if (f->type == FT_VFS) vfs_close(f->vfd);
    if (f->type == FT_PIPE_R || f->type == FT_PIPE_W) {
        pipe_t *pp = f->pipe;
        if (f->type == FT_PIPE_R) pp->readers--; else pp->writers--;
        proc_wake(pp);
        if (!pp->readers && !pp->writers) kfree(pp);
    }
    kfree(f);
}
static void fds_init(proc_t *p) {
    for (int i = 0; i < 3; i++) { lfd_t *f = kmalloc(sizeof *f); memset(f, 0, sizeof *f); f->type = FT_CON; f->refs = 1; p->grp->fds[i] = f; }
}
void linux_proc_cleanup(proc_t *p) {
    if (p->thread) return;                                                     /* threads share the leader's table */
    for (int i = 0; i < LX_MAXFD; i++) if (p->grp->fds[i]) { lfd_put(p->grp->fds[i]); p->grp->fds[i] = NULL; }
    p->grp->cloexec = 0;
}
static void con_write(const char *p, uint64_t n) {
    for (uint64_t i = 0; i < n; i++) { kputc(p[i]); if (cap_n < (int)sizeof cap - 1) cap[cap_n++] = p[i]; }
    cap[cap_n] = 0;
}
const char *linux_capture(void) { return cap; }

/* ---------------------------------------------------------------- time */
static int64_t days_from_civil(int64_t y, unsigned m, unsigned d) {
    y -= m <= 2; int64_t era = (y >= 0 ? y : y - 399) / 400; unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1; unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}
static int lx_sleep(uint64_t ms) { if (ms > 60000) ms = 60000; curp()->sig_wake = 0; proc_sleep_ms((uint32_t)ms); if (curp()->sig_wake) { curp()->sig_wake = 0; return -EINTR; } return 0; }
static uint64_t mono_ns(void) { return (uint64_t)timer_ticks() * (1000000000ull / timer_hz()); }
static int64_t wall_sec(void) {
    clock_t_ c; if (!clock_now(&c)) return 0;
    return days_from_civil(c.y, (unsigned)c.mo, (unsigned)c.d) * 86400 + c.h * 3600 + c.m * 60 + c.s;   /* local time as set in Settings: there is no UTC offset kept here yet */
}

/* ---------------------------------------------------------------- stat */
static void fill_stat(uint64_t buf, uint32_t mode, uint64_t size, uint64_t ino) {
    uint64_t *q = (uint64_t *)(uintptr_t)buf; memset(q, 0, 144);
    q[1] = ino; q[2] = 1; ((uint32_t *)q)[6] = mode; q[6] = size; q[7] = 4096; q[8] = (size + 511) / 512;
    int64_t t = wall_sec(); q[9] = (uint64_t)t; q[11] = (uint64_t)t; q[13] = (uint64_t)t;
}
static uint64_t path_ino(const char *s) { uint64_t h = 1469598103934665603ull; while (*s) { h ^= (uint8_t)*s++; h *= 1099511628211ull; } return 3000 + (h >> 20); }   // ld.so tells loaded objects apart by (dev, ino)
static int64_t stat_path(const char *path, uint64_t buf) {
    uint32_t size = 0; bool dir = false;
    { const uint8_t *es, *ee; if (path[0] && embedded_find(path, &es, &ee)) { fill_stat(buf, 0100755u, (uint64_t)(ee - es), path_ino(path)); return 0; } }
    if (!path[0]) dir = true;
    else if (vfs_stat(path, &size, &dir) < 0) return -fs_errno();
    fill_stat(buf, dir ? (0040000u | 0755u) : (0100000u | 0644u), size, 1000 + (uint64_t)(uint8_t)path[0]);
    return 0;
}
static int64_t stat_fd(lfd_t *f, uint64_t buf) {
    switch (f->type) {
    case FT_CON: fill_stat(buf, 0020000u | 0620u, 0, 1); return 0;
    case FT_NULL: case FT_ZERO: case FT_RAND: fill_stat(buf, 0020000u | 0666u, 0, 2); return 0;
    case FT_DIR: fill_stat(buf, 0040000u | 0755u, 0, 3); return 0;
    case FT_PIPE_R: case FT_PIPE_W: fill_stat(buf, 0010000u | 0600u, 0, 5); return 0;
    case FT_MEM: { const uint8_t *es, *ee; if (!embedded_find(f->path, &es, &ee)) return -EBADF; fill_stat(buf, 0100755u, (uint64_t)(ee - es), path_ino(f->path)); return 0; }
    default: {
        int cur = vfs_lseek(f->vfd, 0, VFS_SEEK_CUR), end = vfs_lseek(f->vfd, 0, VFS_SEEK_END);
        if (cur < 0 || end < 0) return -EBADF;
        vfs_lseek(f->vfd, cur, VFS_SEEK_SET);
        fill_stat(buf, 0100000u | 0644u, (uint64_t)end, 4); return 0;
    }
    }
}

/* ---------------------------------------------------------------- file calls */
static int64_t do_open(uint64_t path_p, uint64_t flags) {
    char p[32]; int sp;
    int e = mkpath(path_p, p, &sp);
    if (e == -ENAMETOOLONG && !(flags & 0x40)) return -ENOENT;                 // no file can have a name this long on SaarFS: "does not exist", like Linux would say for a missing path
    if (e < 0) return e;
    lfd_t t; memset(&t, 0, sizeof t); t.flags = (int)flags;
    bool cx = (flags & 0x80000) != 0;
    if (sp != FT_VFS) { t.type = (uint8_t)sp; return fd_install(&t, cx); }
    { const uint8_t *es, *ee; if (p[0] && embedded_find(p, &es, &ee)) { if ((flags & 3) || (flags & (0x40 | 0x200))) return -EACCES; t.type = FT_MEM; memcpy(t.path, p, strlen(p) + 1); return fd_install(&t, cx); } }
    uint32_t size = 0; bool dir = false;
    bool exists = !p[0] || vfs_stat(p, &size, &dir) == 0;
    if (!p[0]) dir = true;
    if (exists && (flags & 0x80) && (flags & 0x40)) return -EEXIST;           /* O_CREAT | O_EXCL */
    if (!exists && !(flags & 0x40)) return -ENOENT;
    if (exists && dir) {
        if ((flags & 3) != 0) return -EISDIR;
        t.type = FT_DIR; memcpy(t.path, p, strlen(p) + 1); return fd_install(&t, cx);
    }
    if (flags & 0x10000) return -ENOTDIR;                                      /* O_DIRECTORY on a file */
    int v = vfs_open(p, (int)(flags & (3 | 0x40 | 0x200 | 0x400)));
    if (v < 0) return -fs_errno();
    t.type = FT_VFS; t.vfd = v; memcpy(t.path, p, strlen(p) + 1);
    int64_t fd = fd_install(&t, cx);
    if (fd < 0) vfs_close(v);
    return fd;
}
static int64_t do_close(uint64_t fd) {
    lfd_t *f = fd_get(fd); if (!f) return -EBADF;
    curp()->grp->fds[fd] = NULL; curp()->grp->cloexec &= ~(1u << fd);
    lfd_put(f);
    return 0;
}
static void post_signal(proc_t *t, int sig, int code, uint64_t addr);
static bool sig_interrupts(void) { proc_t *p = curp(); p->sig_wake = 0; return (p->sig_pending & ~p->sig_blocked) != 0; }
/* ---- pipes: 4 KiB ring buffer, blocking read/write through the scheduler ---- */
static int64_t pipe_read(lfd_t *f, uint8_t *b, uint64_t n) {
    pipe_t *p = f->pipe;
    for (;;) {
        if (p->n) {
            uint64_t k = n < p->n ? n : p->n;
            for (uint64_t i = 0; i < k; i++) { b[i] = p->buf[p->r]; p->r = (p->r + 1) % sizeof p->buf; }
            p->n -= (uint32_t)k; proc_wake(p);
            return (int64_t)k;
        }
        if (!p->writers) return 0;
        if (f->flags & 0x800) return -EAGAIN;
        proc_block_on(p);
        if (sig_interrupts()) return -LX_ERESTART;
    }
}
static int64_t pipe_write(lfd_t *f, const uint8_t *b, uint64_t n) {
    pipe_t *p = f->pipe; uint64_t done = 0;
    while (done < n) {
        if (!p->readers) { if (!done) post_signal(curp(), 13, 0, 0); return done ? (int64_t)done : -EPIPE; }
        uint64_t room = sizeof p->buf - p->n;
        if (!room) { if (f->flags & 0x800) return done ? (int64_t)done : -EAGAIN; proc_block_on(p); if (sig_interrupts()) return done ? (int64_t)done : -LX_ERESTART; continue; }
        uint64_t k = n - done < room ? n - done : room;
        for (uint64_t i = 0; i < k; i++) { p->buf[p->w] = b[done + i]; p->w = (p->w + 1) % sizeof p->buf; }
        p->n += (uint32_t)k; done += k; proc_wake(p);
    }
    return (int64_t)done;
}
static int64_t do_pipe(uint64_t up, uint64_t flags) {
    if (flags & ~(0x80000ull | 0x800ull)) return -EINVAL;
    if (!uok(up, 8, true)) return -EFAULT;
    pipe_t *pp = kmalloc(sizeof *pp); if (!pp) return -ENOMEM;
    memset(pp, 0, sizeof *pp);
    lfd_t r, w; memset(&r, 0, sizeof r); memset(&w, 0, sizeof w);
    r.type = FT_PIPE_R; w.type = FT_PIPE_W; r.pipe = w.pipe = pp; r.flags = (int)(flags & 0x800); w.flags = (int)(1 | (flags & 0x800));
    pp->readers = 1; pp->writers = 1;
    bool cx = (flags & 0x80000) != 0;
    int64_t a = fd_install(&r, cx); if (a < 0) { kfree(pp); return a; }
    int64_t b = fd_install(&w, cx); if (b < 0) { do_close((uint64_t)a); return b; }   /* closing the read end frees the pipe */
    ((int *)(uintptr_t)up)[0] = (int)a; ((int *)(uintptr_t)up)[1] = (int)b;
    return 0;
}
static int64_t do_dup(uint64_t old, int64_t want, uint64_t flags, bool exact) {
    lfd_t *f = fd_get(old); if (!f) return -EBADF;
    proc_t *p = curp();
    if (exact) {
        if (want < 0 || want >= LX_MAXFD) return -EBADF;
        if ((uint64_t)want == old) return want;
        if (p->grp->fds[want]) { lfd_t *o = p->grp->fds[want]; p->grp->fds[want] = NULL; lfd_put(o); }
    } else {
        want = -1;
        for (int i = (int)flags & 0xFFFF; i < LX_MAXFD; i++) if (!p->grp->fds[i]) { want = i; break; }
        if (want < 0) return -ENFILE;
        flags >>= 16;
    }
    p->grp->fds[want] = f; f->refs++;
    if (flags & 0x80000) p->grp->cloexec |= 1u << want; else p->grp->cloexec &= ~(1u << want);
    return want;
}
static int64_t do_read(uint64_t fd, uint64_t buf, uint64_t n) {
    lfd_t *f = fd_get(fd); if (!f) return -EBADF;
    if (n > 0x100000) n = 0x100000;
    if (!uok(buf, n, true)) return -EFAULT;
    uint8_t *b = (uint8_t *)(uintptr_t)buf;
    switch (f->type) {
    case FT_CON: case FT_NULL: return 0;                                       /* stdin: end of file (no keyboard stream yet) */
    case FT_ZERO: memset(b, 0, n); return (int64_t)n;
    case FT_RAND: return secure_random_fill(b, n);
    case FT_DIR: return -EISDIR;
    case FT_PIPE_R: return pipe_read(f, b, n);
    case FT_PIPE_W: return -EBADF;
    case FT_MEM: { const uint8_t *es, *ee; if (!embedded_find(f->path, &es, &ee)) return -EBADF;
                   uint64_t sz = (uint64_t)(ee - es), pos = (uint64_t)f->pos; if (pos >= sz) return 0; if (n > sz - pos) n = sz - pos;
                   memcpy(b, es + pos, n); f->pos += (int)n; return (int64_t)n; }
    default: {
        uint64_t done = 0;
        while (done < n) {
            uint32_t chunk = (uint32_t)(n - done > 65536 ? 65536 : n - done);
            int r = vfs_read(f->vfd, b + done, chunk);
            if (r < 0) return done ? (int64_t)done : -EBADF;
            done += (uint64_t)r; if ((uint32_t)r < chunk) break;
        }
        return (int64_t)done;
    }
    }
}
static int64_t do_write(uint64_t fd, uint64_t buf, uint64_t n) {
    lfd_t *f = fd_get(fd); if (!f) return -EBADF;
    if (n > 0x100000) n = 0x100000;
    if (!uok(buf, n, false)) return -EFAULT;
    const uint8_t *b = (const uint8_t *)(uintptr_t)buf;
    switch (f->type) {
    case FT_CON: con_write((const char *)b, n); return (int64_t)n;
    case FT_NULL: case FT_ZERO: case FT_RAND: return (int64_t)n;
    case FT_DIR: return -EISDIR;
    case FT_PIPE_W: return pipe_write(f, b, n);
    case FT_PIPE_R: return -EBADF;
    default: {
        if ((f->flags & 3) == 0) return -EBADF;
        uint64_t done = 0;
        while (done < n) {
            uint32_t chunk = (uint32_t)(n - done > 65536 ? 65536 : n - done);
            int r = vfs_write(f->vfd, b + done, chunk);
            if (r <= 0) return done ? (int64_t)done : -fs_errno();
            done += (uint64_t)r;
        }
        return (int64_t)done;
    }
    }
}
typedef struct { uint64_t base, len; } iov_t;
static int64_t do_iov(uint64_t fd, uint64_t iov, uint64_t cnt, bool wr) {
    if (cnt > 64 || !uok(iov, cnt * sizeof(iov_t), false)) return -EINVAL;
    iov_t v[64]; memcpy(v, (const void *)(uintptr_t)iov, cnt * sizeof(iov_t));
    int64_t total = 0;
    for (uint64_t i = 0; i < cnt; i++) {
        if (!v[i].len) continue;
        int64_t r = wr ? do_write(fd, v[i].base, v[i].len) : do_read(fd, v[i].base, v[i].len);
        if (r < 0) return total ? total : r;
        total += r; if ((uint64_t)r < v[i].len) break;
    }
    return total;
}
static int64_t do_lseek(uint64_t fd, int64_t off, uint64_t wh) {
    lfd_t *f = fd_get(fd); if (!f) return -EBADF;
    if (f->type == FT_CON || f->type == FT_PIPE_R || f->type == FT_PIPE_W) return -ESPIPE;
    if (f->type == FT_MEM) { const uint8_t *es, *ee; if (wh > 2 || !embedded_find(f->path, &es, &ee)) return -EINVAL; int64_t np = (wh == 0 ? 0 : wh == 1 ? f->pos : (ee - es)) + off; if (np < 0) return -EINVAL; f->pos = (int)np; return np; }
    if (f->type != FT_VFS) return 0;
    if (wh > 2) return -EINVAL;
    int r = vfs_lseek(f->vfd, (int)off, (int)wh);
    return r < 0 ? -EINVAL : r;
}
static int64_t do_getdents(uint64_t fd, uint64_t buf, uint64_t cap_) {
    lfd_t *f = fd_get(fd); if (!f) return -EBADF;
    if (f->type != FT_DIR) return -ENOTDIR;
    if (!uok(buf, cap_, true)) return -EFAULT;
    uint8_t *o = (uint8_t *)(uintptr_t)buf; uint64_t used = 0;
    for (;;) {
        vfs_dirent_t d; const char *nm; bool dir;
        if (f->pos == 0) { nm = "."; dir = true; }
        else if (f->pos == 1) { nm = ".."; dir = true; }
        else if (vfs_readdir_path(f->path, f->pos - 2, &d) == 0) { nm = d.name; dir = (d.flags & 1) != 0; }
        else break;
        size_t l = strlen(nm); uint64_t rec = (19 + l + 1 + 7) & ~7ull;
        if (used + rec > cap_) { if (!used) return -EINVAL; break; }
        memset(o + used, 0, rec);
        *(uint64_t *)(o + used) = 100 + (uint64_t)f->pos; *(uint64_t *)(o + used + 8) = (uint64_t)f->pos + 1;
        *(uint16_t *)(o + used + 16) = (uint16_t)rec; o[used + 18] = dir ? 4 : 8; memcpy(o + used + 19, nm, l);
        used += rec; f->pos++;
    }
    return (int64_t)used;
}

/* ---------------------------------------------------------------- memory */
static int64_t do_mmap(uint64_t addr, uint64_t len, uint64_t prot, uint64_t flags, uint64_t fd, uint64_t off) {
    if (!len || (off & 4095)) return -EINVAL;
    bool fixed = (flags & 0x10) != 0, noreplace = (flags & 0x100000) != 0;     /* MAP_FIXED / MAP_FIXED_NOREPLACE */
    if ((fixed || noreplace) && (addr & 4095)) return -EINVAL;
    if (prot & ~7ull) return -EINVAL;
    int vp = ((prot & 1) ? VMM_PROT_READ : 0) | ((prot & 2) ? VMM_PROT_WRITE : 0);
    if ((prot & 4) && !vp) vp = VMM_PROT_READ;                                 /* PROT_EXEC alone: pages are executable anyway (no NX yet) */
    bool anon = (flags & 0x20) != 0;
    lfd_t *f = NULL;
    if (!anon) { f = fd_get(fd); if (!f) return -EBADF; if (f->type != FT_VFS && f->type != FT_ZERO && f->type != FT_MEM) return -ENODEV; }
    int fp = anon || f ? (VMM_PROT_READ | VMM_PROT_WRITE) : vp;                /* fill while writable, tighten afterwards */
    uint64_t a;
    if (fixed || noreplace) {                                                  /* only inside the mmap region (the 4 MiB image window cannot be remapped) */
        a = vmm_mmap_at(addr, len, fp, !noreplace);
        if (!a) return noreplace ? -EEXIST : -ENOMEM;
    } else {
        a = addr ? vmm_mmap_at(addr, len, fp, false) : 0;                      /* a free hint is honoured, like Linux */
        if (!a) a = vmm_mmap(len, fp);
    }
    if (!a) return -ENOMEM;
    if (f && f->type == FT_VFS) {                                              /* private file mapping = a copy of the bytes (no page cache yet) */
        int cur = vfs_lseek(f->vfd, 0, VFS_SEEK_CUR);
        if (vfs_lseek(f->vfd, (int)off, VFS_SEEK_SET) < 0) { vmm_munmap(a, len); return -EINVAL; }
        uint64_t done = 0;
        while (done < len) {
            uint32_t chunk = (uint32_t)(len - done > 65536 ? 65536 : len - done);
            int r = vfs_read(f->vfd, (void *)(uintptr_t)(a + done), chunk);
            if (r <= 0) break;
            done += (uint64_t)r; if ((uint32_t)r < chunk) break;
        }
        vfs_lseek(f->vfd, cur, VFS_SEEK_SET);
    }
    if (anon && (flags & 3) == 1) {                                            /* MAP_SHARED|MAP_ANONYMOUS: populate now, then mark so fork shares the frames */
        uint64_t sl = (len + 4095) & ~4095ull;
        if (sl > (128ull << 20)) { vmm_munmap(a, len); return -ENOMEM; }
        for (uint64_t o = 0; o < sl; o += 4096) *(volatile uint8_t *)(uintptr_t)(a + o) = 0;
        if (vmm_mark_shared(a, sl) < 0) { vmm_munmap(a, len); return -ENOMEM; }
    }
    if (f && f->type == FT_MEM) {                                              /* private mapping of an embedded file = copy of the bytes (rest stays zero) */
        const uint8_t *es, *ee;
        if (embedded_find(f->path, &es, &ee) && off < (uint64_t)(ee - es)) { uint64_t n = (uint64_t)(ee - es) - off; if (n > len) n = len; memcpy((void *)(uintptr_t)a, es + off, n); }
    }
    if (vp != (VMM_PROT_READ | VMM_PROT_WRITE)) { if (vmm_mprotect(a, (len + 4095) & ~4095ull, vp) < 0) { vmm_munmap(a, len); return -ENOMEM; } }
    return (int64_t)a;
}
static int64_t do_brk(uint64_t want) {
    proc_t *p = curp();
    if (!want || want < p->grp->brk_base || want > p->grp->brk_limit) return (int64_t)p->grp->brk;
    if (want > p->grp->brk) memset((void *)(uintptr_t)p->grp->brk, 0, want - p->grp->brk);     /* a shrink keeps the pages, so regrown memory must read as zero */
    p->grp->brk = want;                                                             /* pages are demand-zero: nothing to clear */
    return (int64_t)p->grp->brk;
}

/* ---------------------------------------------------------------- unimplemented-call log */
static const struct { uint32_t nr; const char *name; } known[] = {
    {18,"pwrite64"},{22,"pipe"},{23,"select"},{7,"poll"},{32,"dup"},{33,"dup2"},{41,"socket"},{42,"connect"},{43,"accept"},{44,"sendto"},{45,"recvfrom"},
    {46,"sendmsg"},{47,"recvmsg"},{49,"bind"},{50,"listen"},{51,"getsockname"},{54,"setsockopt"},{55,"getsockopt"},{56,"clone"},{57,"fork"},{59,"execve"},
    {61,"wait4"},{74,"fsync"},{77,"ftruncate"},{91,"fchmod"},{92,"chown"},{131,"sigaltstack"},{161,"chroot"},{165,"mount"},{200,"tkill"},{203,"sched_setaffinity"},
    {213,"epoll_create"},{232,"epoll_wait"},{233,"epoll_ctl"},{234,"tgkill"},{257,"openat"},{270,"pselect6"},{271,"ppoll"},{280,"utimensat"},{281,"epoll_pwait"},
    {284,"eventfd"},{290,"eventfd2"},{291,"epoll_create1"},{292,"dup3"},{293,"pipe2"},{294,"inotify_init1"},{302,"prlimit64"},{316,"renameat2"},{319,"memfd_create"},
    {332,"statx"},{334,"rseq"},{435,"clone3"},{437,"openat2"},{439,"faccessat2"},{425,"io_uring_setup"},{16,"ioctl"},{40,"sendfile"},{53,"socketpair"},{288,"accept4"},
    {99,"sysinfo"},{95,"umask"},{157,"prctl"},{285,"fallocate"},{262,"newfstatat"},{307,"sendmmsg"},{299,"recvmmsg"},{285,"fallocate"},{324,"membarrier"},{318,"getrandom"},
};
static void note_missing(uint32_t nr) {
    for (int i = 0; i < nmiss; i++) if (miss[i].nr == nr) { miss[i].hits++; return; }
    if (nmiss < 48) { miss[nmiss].nr = nr; miss[nmiss].hits = 1; nmiss++; }
    const char *nm = "?";
    for (size_t i = 0; i < sizeof known / sizeof known[0]; i++) if (known[i].nr == nr) { nm = known[i].name; break; }
    kprintf("[linux] unimplemented syscall %u (%s) -> ENOSYS\n", nr, nm);
}
void linux_missing_report(void) {
    kprintf("linux syscalls served: %u | distinct unimplemented numbers hit: %d\n", lx_syscalls, nmiss);
    for (int i = 0; i < nmiss; i++) kprintf("  nr %u x%u\n", miss[i].nr, miss[i].hits);
}


/* ---------------------------------------------------------------- stage 3: threads, futex, signals */
#define SIGKILL_ 9
#define SIGSTOP_ 19
#define SA_SIGINFO_ 4ull
#define SA_RESTORER_ 0x04000000ull
#define SA_ONSTACK_ 0x08000000ull
#define SA_NODEFER_ 0x40000000ull
#define SA_RESETHAND_ 0x80000000ull
#define SA_RESTART_ 0x10000000ull
#define SIG_BIT(s) (1ull << ((s) - 1))
#define UNBLOCKABLE (SIG_BIT(9) | SIG_BIT(19))
static bool sig_default_ignored(int s) { return s == 17 || s == 18 || s == 23 || s == 28 || s == 19 || s == 20 || s == 21 || s == 22; }

static uint64_t futex_key(uint64_t va, vm_space_t **as) {                      // MAP_SHARED page: key = physical address (shared between processes); else private (as, va)
    if (vmm_is_shared(va)) { uint64_t pa = vmm_translate(va); if (pa) { *as = NULL; return pa; } }
    *as = curp()->as; return va;
}
static int64_t futex_op(uint64_t uaddr, uint64_t opfull, uint64_t val, uint64_t a3, uint64_t a4, uint64_t val3) {
    int op = (int)(opfull & 127);
    if (uaddr & 3) return -EINVAL;
    switch (op) {
    case 0: case 9: {                                                          /* FUTEX_WAIT / WAIT_BITSET */
        if (!uok(uaddr, 4, false)) return -EFAULT;
        if (op == 9 && !(uint32_t)val3) return -EINVAL;
        if (*(volatile uint32_t *)(uintptr_t)uaddr != (uint32_t)val) return -EAGAIN;
        uint32_t ms = 0; bool timed = false;
        if (a3) {
            if (!uok(a3, 16, false)) return -EFAULT;
            const uint64_t *ts = (const uint64_t *)(uintptr_t)a3; uint64_t ns = ts[0] * 1000000000ull + ts[1];
            if (op == 9) { uint64_t now = (opfull & 256) ? (uint64_t)wall_sec() * 1000000000ull : mono_ns(); ns = ns > now ? ns - now : 0; }
            ms = (uint32_t)(ns / 1000000ull > 60000 ? 60000 : ns / 1000000ull); timed = true;
            if (!ms) return -ETIMEDOUT;
        }
        vm_space_t *fas; uint64_t fk = futex_key(uaddr, &fas);
        int r = proc_futex_wait(fk, fas, ms, timed);
        return r == 0 ? 0 : r == 1 ? -ETIMEDOUT : -EINTR; }
    case 1: case 10: { vm_space_t *fas; uint64_t fk = futex_key(uaddr, &fas); return proc_futex_wake(fk, fas, val > 0x7fffffff ? 0x7fffffff : (int)val); }
    case 3: case 4: {                                                          /* REQUEUE / CMP_REQUEUE: wake val, move up to a3 more to a4 */
        if (!uok(uaddr, 4, false) || !uok(a4, 4, false)) return -EFAULT;
        if (op == 4 && *(volatile uint32_t *)(uintptr_t)uaddr != (uint32_t)val3) return -EAGAIN;
        vm_space_t *fas; uint64_t fk = futex_key(uaddr, &fas); int moved = 0;
        int w = proc_futex_wake(fk, fas, (int)val);
        moved = proc_futex_wake(fk, fas, (int)(a3 > 0x7fffffff ? 0x7fffffff : a3));   /* waiters that cannot be re-keyed are woken; they re-check their futex word */
        return w + moved; }
    default: return -ENOSYS;
    }
}

static bool uput(uint64_t a, const void *src, uint64_t n) { if (!uok(a, n, true)) return false; memcpy((void *)(uintptr_t)a, src, n); return true; }
static bool uget(uint64_t a, void *dst, uint64_t n) { if (!uok(a, n, false)) return false; memcpy(dst, (const void *)(uintptr_t)a, n); return true; }

static int64_t do_clone_thread(regs_t *r, uint64_t flags, uint64_t stack, uint64_t ptid, uint64_t ctid, uint64_t tls) {
    proc_t *par = curp();
    const uint64_t need = 0x100 | 0x800 | 0x10000;                              /* CLONE_VM | CLONE_SIGHAND | CLONE_THREAD */
    if ((flags & need) != need || (flags & 0xFF)) return -EINVAL;
    if (flags & ~(need | 0x200 | 0x400 | 0x40000 | 0x80000 | 0x100000 | 0x200000 | 0x1000000 | 0x400000)) return -EINVAL;
    if (!(flags & 0x400) || !(flags & 0x200)) return -EINVAL;                   /* FILES + FS must be shared */
    if (flags & 0x100000 && !uok(ptid, 4, true)) return -EFAULT;
    if (flags & (0x200000 | 0x1000000) && !uok(ctid, 4, true)) return -EFAULT;
    proc_t *c = proc_thread_create(par);
    if (!c) return -EAGAIN;
    int tid = c->pid;
    c->fs_base = (flags & 0x80000) ? tls : rdmsr(0xC0000100);
    if (flags & 0x200000) c->clear_tid = ctid;
    if (flags & 0x100000) *(int *)(uintptr_t)ptid = tid;
    if (flags & 0x1000000) *(int *)(uintptr_t)ctid = tid;
    __asm__ volatile("fxsave %0" : "=m"(*(uint8_t (*)[512])par->fx));
    memcpy(c->fx, par->fx, 512);
    regs_t f = *r; f.rax = 0; if (stack) f.rsp = stack;
    proc_start(c, &f);
    return tid;
}
static void thread_exit_now(void) {                                            /* SYS_exit of a non-leader thread */
    proc_t *p = curp();
    if (p->clear_tid && uok(p->clear_tid, 4, true)) { *(volatile uint32_t *)(uintptr_t)p->clear_tid = 0; { vm_space_t *fas; uint64_t fk = futex_key(p->clear_tid, &fas); proc_futex_wake(fk, fas, 1); } }
    proc_exit_thread();
}

/* One signal per call is turned into a user-mode handler frame (x86-64 rt_sigframe layout: restorer, ucontext, siginfo, FXSAVE area). */
#define UC_SIZE 432
#define FRAME_SIZE (8 + UC_SIZE + 128 + 512 + 64)
static bool build_frame(regs_t *r, proc_t *p, int sig) {
    uint64_t h = p->grp->sa[sig].handler, fl = p->grp->sa[sig].flags, rs = p->grp->sa[sig].restorer;
    if (!(fl & SA_RESTORER_)) return false;
    uint64_t top = r->rsp - 128;                                                // skip the red zone
    bool on_alt = p->alt_size && !(p->alt_flags & 2) && r->rsp >= p->alt_sp && r->rsp < p->alt_sp + p->alt_size;
    if ((fl & SA_ONSTACK_) && p->alt_size && !(p->alt_flags & 2) && !on_alt) top = p->alt_sp + p->alt_size;
    uint64_t base = (top - FRAME_SIZE) & ~15ull; base -= 8;                    // base % 16 == 8 as at a function entry after the call
    uint64_t uc = base + 8, si = uc + UC_SIZE, fx = (si + 128 + 15) & ~15ull;
    if (!uok(base, FRAME_SIZE, true) || base >= top) return false;
    uint8_t *ub = (uint8_t *)(uintptr_t)base;
    memset(ub, 0, FRAME_SIZE);
    *(uint64_t *)(uintptr_t)base = rs;
    uint8_t *u = (uint8_t *)(uintptr_t)uc;
    *(uint64_t *)(u + 16) = p->alt_sp; *(uint32_t *)(u + 24) = on_alt ? 1 : (p->alt_size ? 0 : 2); *(uint64_t *)(u + 32) = p->alt_size;
    uint64_t *g = (uint64_t *)(u + 40);
    g[0] = r->r8; g[1] = r->r9; g[2] = r->r10; g[3] = r->r11; g[4] = r->r12; g[5] = r->r13; g[6] = r->r14; g[7] = r->r15;
    g[8] = r->rdi; g[9] = r->rsi; g[10] = r->rbp; g[11] = r->rbx; g[12] = r->rdx; g[13] = r->rax; g[14] = r->rcx; g[15] = r->rsp; g[16] = r->rip; g[17] = r->rflags;
    g[18] = 0x33; g[19] = 0; g[20] = 0; g[21] = 0; g[22] = p->sig_addr;
    *(uint64_t *)(u + 224) = fx;                                               // fpregs pointer
    *(uint64_t *)(u + 296) = p->use_saved ? p->saved_mask : p->sig_blocked;    // uc_sigmask: restored by rt_sigreturn
    p->use_saved = 0;
    __asm__ volatile("fxsave %0" : "=m"(*(uint8_t (*)[512])(uintptr_t)fx));
    uint32_t *sp = (uint32_t *)(uintptr_t)si; sp[0] = (uint32_t)sig; sp[1] = 0; sp[2] = (uint32_t)p->sig_code; *(uint64_t *)(uintptr_t)(si + 16) = p->sig_addr;
    p->sig_blocked |= p->grp->sa[sig].mask | ((fl & SA_NODEFER_) ? 0 : SIG_BIT(sig));
    p->sig_blocked &= ~UNBLOCKABLE;
    if (fl & SA_RESETHAND_) { p->grp->sa[sig].handler = 0; }
    memcpy(p->fx, proc_fx_init, 512); __asm__ volatile("fxrstor %0" : : "m"(*(const uint8_t (*)[512])proc_fx_init));
    r->rip = h; r->rsp = base; r->rdi = (uint64_t)sig; r->rsi = (fl & SA_SIGINFO_) ? si : 0; r->rdx = (fl & SA_SIGINFO_) ? uc : 0; r->rax = 0;
    r->rflags = (r->rflags & ~0x500ull) | 0x2;                                 // clear DF and TF
    return true;
}
static int64_t do_sigreturn(regs_t *r) {
    proc_t *p = curp(); uint64_t uc = r->rsp;
    if (!uok(uc, UC_SIZE, false)) proc_group_kill(p, 11);
    const uint8_t *u = (const uint8_t *)(uintptr_t)uc; const uint64_t *g = (const uint64_t *)(u + 40);
    if (g[16] >= 0x0000800000000000ull || g[15] >= 0x0000800000000000ull) proc_group_kill(p, 11);   // forged frame: never enter the kernel half
    r->r8 = g[0]; r->r9 = g[1]; r->r10 = g[2]; r->r11 = g[3]; r->r12 = g[4]; r->r13 = g[5]; r->r14 = g[6]; r->r15 = g[7];
    r->rdi = g[8]; r->rsi = g[9]; r->rbp = g[10]; r->rbx = g[11]; r->rdx = g[12]; r->rcx = g[14]; r->rsp = g[15]; r->rip = g[16];
    r->rflags = (g[17] & 0xDD5ull) | 0x202ull; r->cs = 0x1B; r->ss = 0x23;
    p->sig_blocked = *(const uint64_t *)(u + 296) & ~UNBLOCKABLE;
    uint64_t fx = *(const uint64_t *)(u + 224);
    if (fx && uok(fx, 512, false)) {
        memcpy(p->fx, (const void *)(uintptr_t)fx, 512); *(uint32_t *)(p->fx + 24) &= 0xFFFFu;
        __asm__ volatile("fxrstor %0" : : "m"(*(const uint8_t (*)[512])p->fx));
    }
    return (int64_t)g[13];                                                     // linux_syscall stores this in rax: the interrupted rax comes back
}
static void post_signal(proc_t *t, int sig, int code, uint64_t addr) {
    proc_t *g = t->grp; uint64_t b = SIG_BIT(sig);
    if (t->state == PS_ZOMBIE) return;
    if (sig == SIGKILL_ || (g->sa[sig].handler == 0 && !(t->sig_blocked & b) && !sig_default_ignored(sig))) { proc_group_kill(t, sig); return; }
    if (g->sa[sig].handler == 1 || (g->sa[sig].handler == 0 && sig_default_ignored(sig))) return;   // SIG_IGN / default-ignore
    t->sig_pending |= b; t->sig_code = code; t->sig_addr = addr;
    if (t != curp()) proc_wake_signal(t);
}
static proc_t *pick_target(proc_t *any, int sig) {                             // process-directed signal: first thread that does not block it
    proc_t *g = any->grp, *first = g; uint64_t b = SIG_BIT(sig);
    if (!(any->sig_blocked & b)) return any;
    for (int i = 0; i < MAX_PROCS; i++) { proc_t *q = proc_slot(i); if (q && q->grp == g && q->state != PS_ZOMBIE && !(q->sig_blocked & b)) return q; }
    return first;
}
void linux_signal_check(regs_t *r) {
    proc_t *p = curp(); if (!p || (r->cs & 3) != 3) return;
    for (;;) {
        uint64_t pend = p->sig_pending & ~(p->sig_blocked & ~UNBLOCKABLE);
        if (!pend) { if (p->use_saved) { p->sig_blocked = p->saved_mask; p->use_saved = 0; } return; }
        int sig = __builtin_ctzll(pend) + 1; p->sig_pending &= ~SIG_BIT(sig);
        uint64_t h = p->grp->sa[sig].handler;
        if (h == 1) continue;
        if (h == 0) { if (sig_default_ignored(sig)) continue; proc_group_kill(p, sig); }
        if (!build_frame(r, p, sig)) { kprintf("[linux] cannot build signal frame for %d\n", sig); proc_group_kill(p, 11); }
        return;
    }
}
bool linux_fault_signal(regs_t *r, int sig, uint64_t addr, int code) {
    proc_t *p = curp(); if (!p) return false;
    uint64_t h = p->grp->sa[sig].handler;
    if (h <= 1 || (p->sig_blocked & SIG_BIT(sig))) return false;               // default/ignored/blocked synchronous fault = terminate (as Linux does)
    p->sig_code = code; p->sig_addr = addr;
    return build_frame(r, p, sig);
}
static int64_t sys_sigaction(uint64_t sig, uint64_t act, uint64_t oact, uint64_t size) {
    proc_t *g = curp()->grp;
    if (size != 8 || sig < 1 || sig > 64) return -EINVAL;
    if (act && (sig == SIGKILL_ || sig == SIGSTOP_)) return -EINVAL;
    uint64_t old[4] = { g->sa[sig].handler, g->sa[sig].flags, g->sa[sig].restorer, g->sa[sig].mask };
    if (oact && !uput(oact, old, 32)) return -EFAULT;
    if (act) { uint64_t n[4]; if (!uget(act, n, 32)) return -EFAULT; g->sa[sig].handler = n[0]; g->sa[sig].flags = n[1]; g->sa[sig].restorer = n[2]; g->sa[sig].mask = n[3] & ~UNBLOCKABLE; }
    return 0;
}
static int64_t sys_sigprocmask(uint64_t how, uint64_t set, uint64_t oset, uint64_t size) {
    proc_t *p = curp();
    if (size != 8) return -EINVAL;
    if (oset && !uput(oset, &p->sig_blocked, 8)) return -EFAULT;
    if (set) {
        uint64_t m; if (!uget(set, &m, 8)) return -EFAULT; m &= ~UNBLOCKABLE;
        if (how == 0) p->sig_blocked |= m; else if (how == 1) p->sig_blocked &= ~m; else if (how == 2) p->sig_blocked = m; else return -EINVAL;
    }
    return 0;
}
static int64_t sys_sigaltstack(uint64_t ss, uint64_t oss) {
    proc_t *p = curp();
    if (oss) { uint64_t o[3] = { p->alt_sp, 0, p->alt_size }; o[1] = p->alt_size ? (p->alt_flags & 2 ? 2 : 0) : 2; if (!uput(oss, o, 24)) return -EFAULT; }
    if (ss) { uint64_t n[3]; if (!uget(ss, n, 24)) return -EFAULT;
        if (n[1] & 2) { p->alt_size = 0; p->alt_sp = 0; p->alt_flags = 2; }
        else { if (n[2] < 2048) return -12; p->alt_sp = n[0]; p->alt_size = n[2]; p->alt_flags = 0; } }
    return 0;
}
static int64_t sys_kill(int pid, int sig, int code) {
    if (sig < 0 || sig > 64) return -EINVAL;
    proc_t *q = proc_find(pid); if (!q || q->state == PS_ZOMBIE) return -ESRCH;
    if (!sig) return 0;
    post_signal(pick_target(q, sig), sig, code, (uint64_t)curp()->tgid);
    return 0;
}
static int64_t sys_tgkill(int tgid, int tid, int sig) {
    if (sig < 0 || sig > 64) return -EINVAL;
    proc_t *q = proc_find(tid); if (!q || q->state == PS_ZOMBIE || (tgid > 0 && q->tgid != tgid)) return -ESRCH;
    if (!sig) return 0;
    post_signal(q, sig, -6, (uint64_t)curp()->tgid);
    return 0;
}

static int64_t do_fork(regs_t *r, bool vfork, uint64_t newsp);
static int64_t do_execve(regs_t *r, uint64_t upath, uint64_t uargv, uint64_t uenvp);
/* ---------------------------------------------------------------- dispatcher */
static int64_t dispatch(regs_t *r) {
    uint64_t nr = r->rax, a0 = r->rdi, a1 = r->rsi, a2 = r->rdx, a3 = r->r10, a4 = r->r8, a5 = r->r9;
    char p[32]; int sp, e;
    switch (nr) {
    case 0:   return do_read(a0, a1, a2);
    case 1:   return do_write(a0, a1, a2);
    case 2:   return do_open(a0, a1);
    case 3:   return do_close(a0);
    case 4: case 6: { if ((e = mkpath(a0, p, &sp)) < 0) return e; if (!uok(a1, 144, true)) return -EFAULT;
                      if (sp != FT_VFS) { lfd_t t; memset(&t, 0, sizeof t); t.type = (uint8_t)sp; return stat_fd(&t, a1); } return stat_path(p, a1); }
    case 5: { lfd_t *f = fd_get(a0); if (!f) return -EBADF; if (!uok(a1, 144, true)) return -EFAULT; return stat_fd(f, a1); }
    case 8:   return do_lseek(a0, (int64_t)a1, a2);
    case 9:   return do_mmap(a0, a1, a2, a3, a4, a5);
    case 10:  { if (a0 >= VMM_BASE && a0 < VMM_END) return vmm_mprotect(a0, a1, ((a2 & 1) ? VMM_PROT_READ : 0) | ((a2 & 2) ? VMM_PROT_WRITE : 0)) < 0 ? -ENOMEM : 0;
                return 0; }                                                    /* inside the window pages stay read/write/execute */
    case 11:  { if (!(a0 >= VMM_BASE && a0 < VMM_END)) return -EINVAL; return vmm_munmap(a0, a1) < 0 ? -EINVAL : 0; }
    case 12:  return do_brk(a0);
    case 13:  return sys_sigaction(a0, a1, a2, a3);
    case 14:  return sys_sigprocmask(a0, a1, a2, a3);
    case 131: return sys_sigaltstack(a0, a1);
    case 15:  return do_sigreturn(r);
    case 127: { uint64_t pd = curp()->sig_pending; if (a1 != 8) return -EINVAL; return uput(a0, &pd, 8) ? 0 : -EFAULT; }
    case 130: { uint64_t m; if (a1 != 8 || !uget(a0, &m, 8)) return -EINVAL; proc_t *cp = curp(); uint64_t old = cp->sig_blocked; cp->sig_blocked = m & ~UNBLOCKABLE;
                cp->sig_wake = 0;
                while (!(cp->sig_pending & ~cp->sig_blocked)) { cp->state = PS_BLOCKED; cp->wait_obj = &cp->sig_pending; proc_yield_blocked(); }
                cp->sig_wake = 0; cp->saved_mask = old; cp->use_saved = 1; return -EINTR; }
    case 16: { lfd_t *f = fd_get(a0); if (!f) return -EBADF;
               if (f->type == FT_CON && a1 == 0x5413) { if (!uok(a2, 8, true)) return -EFAULT; uint16_t *w = (uint16_t *)(uintptr_t)a2; w[0] = 25; w[1] = 80; w[2] = 0; w[3] = 0; return 0; }
               return -ENOTTY; }
    case 17: { lfd_t *f = fd_get(a0); if (!f) return -EBADF;
               if (f->type == FT_MEM) { int sv = f->pos; f->pos = (int)a3; int64_t rr = do_read(a0, a1, a2); f->pos = sv; return rr; }
               if (f->type != FT_VFS) return -ESPIPE;
               int cur = vfs_lseek(f->vfd, 0, VFS_SEEK_CUR); if (vfs_lseek(f->vfd, (int)a3, VFS_SEEK_SET) < 0) return -EINVAL;
               int64_t rr = do_read(a0, a1, a2); vfs_lseek(f->vfd, cur, VFS_SEEK_SET); return rr; }
    case 19:  return do_iov(a0, a1, a2, false);
    case 20:  return do_iov(a0, a1, a2, true);
    case 21: case 269: { uint64_t pp = nr == 21 ? a0 : a1; if ((e = mkpath(pp, p, &sp)) < 0) return e == -ENAMETOOLONG ? -ENOENT : e; if (sp != FT_VFS || !p[0]) return 0;
                         { const uint8_t *es, *ee; if (embedded_find(p, &es, &ee)) return 0; }
                         return vfs_stat(p, NULL, NULL) == 0 ? 0 : -ENOENT; }
    case 140: { if (a0 != 0) return -EINVAL;                                     /* getpriority(PRIO_PROCESS, who): kernel ABI returns 20 - nice */
                int n = proc_get_nice((int)a1); return n == -1000 ? -ESRCH : 20 - n; }
    case 141: { if (a0 != 0) return -EINVAL;                                     /* setpriority(PRIO_PROCESS, who, prio) */
                return proc_set_nice((int)a1, (int)a2) < 0 ? -ESRCH : 0; }
    case 24:  proc_yield(); return 0;                                          /* sched_yield */
    case 25:  { if (a3 & ~1ull) return -EINVAL;                                  /* MREMAP_MAYMOVE only; FIXED/DONTUNMAP unsupported */
                uint64_t n = vmm_mremap(a0, a1, a2, (a3 & 1) != 0); return n ? (int64_t)n : -ENOMEM; }
    case 28:  return 0;                                                        /* madvise */
    case 35: { if (!uok(a0, 16, false)) return -EFAULT; const uint64_t *ts = (const uint64_t *)(uintptr_t)a0;
               return lx_sleep(ts[0] * 1000 + ts[1] / 1000000); }
    case 39: return curp()->tgid;
    case 186: return curp()->pid;
    case 110: return curp()->ppid;
    case 22:  return do_pipe(a0, 0);
    case 293: return do_pipe(a0, a1);
    case 32:  return do_dup(a0, 0, 0, false);
    case 33:  return do_dup(a0, (int64_t)a1, 0, true);
    case 292: if (a2 & ~0x80000ull) return -EINVAL; if (a0 == a1) return -EINVAL; return do_dup(a0, (int64_t)a1, a2, true);
    case 57: return do_fork(r, false, 0);
    case 58: return do_fork(r, true, 0);                                       /* vfork */
    case 56:  if (a0 & 0x10000) return do_clone_thread(r, a0, a1, a2, a3, a4);
              if ((a0 & 0xFF) == 17 && (a0 & ~0xFFull) == 0x4100) return do_fork(r, true, a1);   /* clone(CLONE_VM|CLONE_VFORK|SIGCHLD) = posix_spawn / vfork */
              if ((a0 & 0xFF) != 17 || (a0 & ~0xFFull)) { note_missing(56); return -ENOSYS; }   /* clone(SIGCHLD) == fork */
              return do_fork(r, false, 0);
    case 59:  return do_execve(r, a0, a1, a2);
    case 61:  { int st = 0; if (a1 && !uok(a1, 4, true)) return -EFAULT; int rr = proc_wait((int)a0, &st, (int)a2);
                if (rr > 0 && a1) { *(int *)(uintptr_t)a1 = st; }
                return rr; }
    case 60:  if (curp()->thread) thread_exit_now();
              proc_exit((int)((a0 & 0xFF) << 8), (uint32_t)(a0 & 0xFF));
    case 231: proc_exit((int)((a0 & 0xFF) << 8), (uint32_t)(a0 & 0xFF));
    case 62: return sys_kill((int)a0, (int)a1, 0);
    case 200: return sys_tgkill(0, (int)a0, (int)a1);
    case 234: return sys_tgkill((int)a0, (int)a1, (int)a2);
    case 63: { if (!uok(a0, 390, true)) return -EFAULT; char *u = (char *)(uintptr_t)a0; memset(u, 0, 390);
               memcpy(u, "Linux", 6); memcpy(u + 65, "saaros", 7); memcpy(u + 130, "6.1.0-saaros-compat", 20); memcpy(u + 195, "SaarOS 8.13 linux-compat stage 2", 33); memcpy(u + 260, "x86_64", 7); return 0; }
    case 72: { lfd_t *f = fd_get(a0); if (!f) return -EBADF;
               if (a1 == 3) return f->flags;
               if (a1 == 1) return (curp()->grp->cloexec >> a0) & 1;
               if (a1 == 2) { if (a2 & 1) curp()->grp->cloexec |= 1u << a0; else curp()->grp->cloexec &= ~(1u << a0); return 0; }
               if (a1 == 4) { f->flags = (f->flags & ~0x800) | (int)(a2 & 0x800); return 0; }
               if (a1 == 0 || a1 == 1030) return do_dup(a0, 0, (a2 & 0xFFFF) | (a1 == 1030 ? 0x80000ull << 16 : 0), false);
               return -EINVAL; }
    case 77: case 74: case 75: return nr == 77 ? -ENOSYS : 0;
    case 79: { if (!uok(a0, 2, true) || a1 < 2) return -ERANGE; ((char *)(uintptr_t)a0)[0] = '/'; ((char *)(uintptr_t)a0)[1] = 0; return 2; }
    case 78: case 217: return do_getdents(a0, a1, a2);
    case 82: { char q[32]; int s2; if ((e = mkpath(a0, p, &sp)) < 0) return e; if ((e = mkpath(a1, q, &s2)) < 0) return e;
               return vfs_rename(p, q) < 0 ? -fs_errno() : 0; }
    case 83: case 258: { uint64_t pp = nr == 83 ? a0 : a1; if ((e = mkpath(pp, p, &sp)) < 0) return e; return vfs_mkdir(p) < 0 ? -fs_errno() : 0; }
    case 84:  { if ((e = mkpath(a0, p, &sp)) < 0) return e; return vfs_rmdir(p) < 0 ? -fs_errno() : 0; }
    case 87:  { if ((e = mkpath(a0, p, &sp)) < 0) return e; return vfs_remove(p) < 0 ? -fs_errno() : 0; }
    case 263: { if ((e = mkpath(a1, p, &sp)) < 0) return e; return (a2 & 0x200 ? vfs_rmdir(p) : vfs_remove(p)) < 0 ? -fs_errno() : 0; }
    case 89: case 267: return -EINVAL;                                         /* readlink: nothing is a symlink */
    case 95:  return 18;                                                       /* umask */
    case 96: { if (!uok(a0, 16, true)) return -EFAULT; uint64_t *t = (uint64_t *)(uintptr_t)a0; t[0] = (uint64_t)wall_sec(); t[1] = 0; return 0; }
    case 97: case 302: { uint64_t out = nr == 97 ? a1 : a3; if (!out) return 0; if (!uok(out, 16, true)) return -EFAULT; uint64_t *q = (uint64_t *)(uintptr_t)out;
                         uint64_t res = nr == 97 ? a0 : a1; q[0] = res == 3 ? STACK_RESERVE : ~0ull; q[1] = ~0ull; return 0; }
    case 99: { if (!uok(a0, 112, true)) return -EFAULT; uint64_t *s = (uint64_t *)(uintptr_t)a0; memset(s, 0, 112);
               s[0] = timer_ticks() / timer_hz(); s[4] = (uint64_t)pmm_total_count() * 4096; s[5] = (uint64_t)pmm_free_count() * 4096; ((uint16_t *)s)[40] = 1; ((uint32_t *)s)[26] = 1; return 0; }
    case 102: case 104: case 107: case 108: return 0;                          /* uid/gid: everything is root for now */
    case 157: return a0 == 15 ? 0 : -EINVAL;                                   /* prctl(PR_SET_NAME) only */
    case 158: { if (a0 == 0x1002) { if (!(a1 < 0x0000800000000000ull)) return -EINVAL; wrmsr(0xC0000100, a1); return 0; }
                if (a0 == 0x1003) { if (!uok(a1, 8, true)) return -EFAULT; *(uint64_t *)(uintptr_t)a1 = rdmsr(0xC0000100); return 0; }
                return -EINVAL; }
    case 201: { int64_t t = wall_sec(); if (a0) { if (!uok(a0, 8, true)) return -EFAULT; *(int64_t *)(uintptr_t)a0 = t; } return t; }
    case 202: return futex_op(a0, a1, a2, a3, a4, a5);
    case 204: { if (a1 < 8 || !uok(a2, 8, true)) return -EINVAL; *(uint64_t *)(uintptr_t)a2 = 1; return 8; }
    case 218: curp()->clear_tid = a0; return curp()->pid;                              /* set_tid_address -> tid */
    case 228: case 229: { if (!uok(a1, 16, true)) return -EFAULT; uint64_t *t = (uint64_t *)(uintptr_t)a1;
                          if (nr == 229) { t[0] = 0; t[1] = 1000000000ull / timer_hz(); return 0; }
                          if (a0 == 0) { t[0] = (uint64_t)wall_sec(); t[1] = 0; }
                          else if (a0 == 2 || a0 == 3) { uint64_t ns = (uint64_t)curp()->cpu_ticks * (1000000000ull / timer_hz()); t[0] = ns / 1000000000ull; t[1] = ns % 1000000000ull; }   /* process/thread CPU time = ticks the scheduler charged */
                          else if (a0 == 1 || a0 == 4 || a0 == 6 || a0 == 7) { uint64_t ns = mono_ns(); t[0] = ns / 1000000000ull; t[1] = ns % 1000000000ull; }
                          else { return -EINVAL; }
                          return 0; }
    case 230: { if (!uok(a2, 16, false)) return -EFAULT; const uint64_t *ts = (const uint64_t *)(uintptr_t)a2; return lx_sleep(ts[0] * 1000 + ts[1] / 1000000); }
    case 257: { if ((int64_t)a0 != -100 && !(a1 && *(const char *)(uintptr_t)a1 == '/')) return -EBADF; return do_open(a1, a2); }
    case 262: { if (a3 & 0x1000) {
                    lfd_t *f = fd_get(a0);
                    if (!f) return -EBADF;
                    if (!uok(a2, 144, true)) return -EFAULT;
                    return stat_fd(f, a2);
                }
                if ((e = mkpath(a1, p, &sp)) < 0) return e;
                if (!uok(a2, 144, true)) return -EFAULT;
                if (sp != FT_VFS) { lfd_t t; memset(&t, 0, sizeof t); t.type = (uint8_t)sp; return stat_fd(&t, a2); }
                return stat_path(p, a2); }
    case 273: return 0;                                                        /* set_robust_list */
    case 318: { if (a2 & ~3ull) return -EINVAL; if (a1 > 0x100000) a1 = 0x100000; if (!uok(a0, a1, true)) return -EFAULT; return secure_random_fill((uint8_t *)(uintptr_t)a0, a1); }
    case 334: return -ENOSYS;                                                  /* rseq: libc falls back cleanly */
    case 41: return -EAFNOSUPPORT;                                             /* no network stack yet: sockets fail the way a kernel without them does */
    default: note_missing((uint32_t)nr); return -ENOSYS;
    }
}
void linux_syscall(regs_t *r) {
    if (!lx_active) { r->rax = (uint64_t)-(int64_t)ENOSYS; return; }
    lx_syscalls++;
    uint64_t nr = r->rax;
    int64_t ret = dispatch(r);
    if (ret == -LX_ERESTART) {                                                 // blocking call woken by a signal: restart (SA_RESTART / nothing to deliver) or EINTR
        proc_t *p = curp(); uint64_t pend = p->sig_pending & ~p->sig_blocked;
        bool restart = true;
        if (pend) restart = (p->grp->sa[__builtin_ctzll(pend) + 1].flags & SA_RESTART_) != 0;
        if (restart) { r->rax = nr; r->rip -= 2; linux_signal_check(r); return; }   // re-executes the 2-byte syscall instruction after the handler
        ret = -EINTR;
    }
    r->rax = (uint64_t)ret;
    linux_signal_check(r);
    proc_resched_check();
}

/* ---------------------------------------------------------------- ELF64 loader */
typedef struct { uint8_t id[16]; uint16_t type, machine; uint32_t version; uint64_t entry, phoff, shoff; uint32_t flags; uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx; } ehdr_t;
typedef struct { uint32_t type, flags; uint64_t off, vaddr, paddr, filesz, memsz, align; } phdr_t;
typedef int (*rd_fn)(void *ctx, uint32_t off, void *buf, uint32_t n);   /* bytes read, or < 0 */
typedef struct { const uint8_t *img; uint32_t len; } mem_src_t;
static int mem_rd(void *c, uint32_t off, void *buf, uint32_t n) {
    mem_src_t *m = c; if (off > m->len) return -1; if (n > m->len - off) n = m->len - off; memcpy(buf, m->img + off, n); return (int)n;
}
static int file_rd(void *c, uint32_t off, void *buf, uint32_t n) { return vfs_read_at((const char *)c, off, buf, n); }
static int rd_full(rd_fn rd, void *c, uint32_t off, void *buf, uint32_t n) {
    uint8_t *b = buf; uint32_t done = 0;
    while (done < n) { int r = rd(c, off + done, b + done, n - done > 32768 ? 32768 : n - done); if (r <= 0) return -1; done += (uint32_t)r; }
    return 0;
}
const char *linux_strerr(int e) {
    switch (e) {
    case -1: return "cannot read the file"; case -2: return "not a 64-bit x86-64 Linux ELF executable";
    case -3: return "dynamically linked (needs ld.so + shared libraries: not supported yet, link with -static)";
    case -4: return "does not fit the user window (link at 0x800000, e.g. -Wl,-Ttext-segment=0x800000, or build static-PIE)";
    case -5: return "this CPU has no SYSCALL instruction"; case -6: return "secure RDRAND entropy is unavailable (refusing an insecure fallback)"; default: return "unknown error";
    }
}

typedef struct { ehdr_t eh; phdr_t ph[24]; uint64_t bias, hi; char interp[64]; } elfinfo_t;
typedef struct { rd_fn rd; void *ctx; mem_src_t m; char path[32]; uint32_t size; } image_t;

/* validate an ELF without touching any address space: 0, or -1 read error / -2 not ELF64 x86-64 / -3 dynamic / -4 does not fit the window */
static int elf_prepare(rd_fn rd, void *ctx, elfinfo_t *e, uint32_t file_len) {
    ehdr_t *eh = &e->eh;
    if (rd_full(rd, ctx, 0, eh, sizeof *eh) < 0) return -1;
    if (eh->id[0] != 0x7F || eh->id[1] != 'E' || eh->id[2] != 'L' || eh->id[3] != 'F' || eh->id[4] != 2 || eh->id[5] != 1 || eh->machine != 62 ||
        (eh->type != 2 && eh->type != 3) || eh->phentsize != sizeof(phdr_t) || eh->phnum == 0 || eh->phnum > 24) return -2;
    if (rd_full(rd, ctx, (uint32_t)eh->phoff, e->ph, eh->phnum * sizeof(phdr_t)) < 0) return -1;
    uint64_t lo = ~0ull, hi = 0; e->interp[0] = 0;
    for (int i = 0; i < eh->phnum; i++) {
        if (e->ph[i].type == 3) {                                             /* PT_INTERP: the dynamic loader is mapped next to the program by elf_build */
            if (eh->type != 3 || e->ph[i].filesz < 2 || e->ph[i].filesz > sizeof e->interp) return -3;
            if (rd_full(rd, ctx, (uint32_t)e->ph[i].off, e->interp, (uint32_t)e->ph[i].filesz) < 0) return -1;
            e->interp[sizeof e->interp - 1] = 0; continue;
        }
        if (e->ph[i].type != 1 || !e->ph[i].memsz) continue;
        if (e->ph[i].vaddr > ~0ull - e->ph[i].memsz) return -4;               /* vaddr + memsz would wrap around 2^64 */
        if (e->ph[i].vaddr < lo) lo = e->ph[i].vaddr;
        if (e->ph[i].vaddr + e->ph[i].memsz > hi) hi = e->ph[i].vaddr + e->ph[i].memsz;
        if (e->ph[i].filesz > e->ph[i].memsz) return -2;
    }
    if (lo == ~0ull) return -2;
    e->bias = eh->type == 3 ? USER_BASE - (lo & ~4095ull) : 0;
    uint64_t top = USER_BASE + USER_SIZE;
    if (lo + e->bias < USER_BASE || hi + e->bias > top - STACK_RESERVE - 0x10000) return -4;
    e->hi = hi + e->bias;
    {   /* then the strict structural check (saar_elf, Rust) BEFORE anything is mapped: overflowing vaddr+memsz, segments in the kernel half, overlaps, filesz > memsz, segments outside the file, entry outside code */
        elf_info_t vi; int vr = elf_validate((const uint8_t *)eh, (const uint8_t *)e->ph, file_len, &vi);
        if (vr == ELF_E_KERNEL || vr == ELF_E_MEMORY) return -4;
        if (vr != ELF_OK) return -2;
    }
    return 0;
}
static int image_open(const char *raw, image_t *im);
/* map the dynamic loader (ET_DYN) into the mmap region of the CURRENT address space: its load bias and entry point, or -1 */
static int load_interp(const char *path, uint64_t *bias_out, uint64_t *entry_out) {   /* validated like the program itself */
    image_t im; ehdr_t eh; phdr_t ph[16];
    if (image_open(path, &im) < 0) return -1;
    if (rd_full(im.rd, im.ctx, 0, &eh, sizeof eh) < 0) return -1;
    if (eh.id[0] != 0x7F || eh.id[1] != 'E' || eh.id[2] != 'L' || eh.id[3] != 'F' || eh.id[4] != 2 || eh.machine != 62 || eh.type != 3 || eh.phentsize != sizeof(phdr_t) || eh.phnum == 0 || eh.phnum > 16) return -1;
    if (rd_full(im.rd, im.ctx, (uint32_t)eh.phoff, ph, eh.phnum * sizeof(phdr_t)) < 0) return -1;
    { elf_info_t vi; if (elf_validate((const uint8_t *)&eh, (const uint8_t *)ph, im.size, &vi) != ELF_OK) return -1; }
    uint64_t lo = ~0ull, hi = 0;
    for (int i = 0; i < eh.phnum; i++) { if (ph[i].type != 1 || !ph[i].memsz) continue; if (ph[i].vaddr < lo) lo = ph[i].vaddr; if (ph[i].vaddr + ph[i].memsz > hi) hi = ph[i].vaddr + ph[i].memsz; }
    if (lo == ~0ull) return -1;
    lo &= ~4095ull; hi = (hi + 4095) & ~4095ull;
    uint64_t base = vmm_mmap(hi - lo, VMM_PROT_READ | VMM_PROT_WRITE); if (!base) return -1;
    uint64_t bias = base - lo;
    for (int i = 0; i < eh.phnum; i++) {
        if (ph[i].type != 1 || !ph[i].filesz) continue;
        if (rd_full(im.rd, im.ctx, (uint32_t)ph[i].off, (void *)(uintptr_t)(ph[i].vaddr + bias), (uint32_t)ph[i].filesz) < 0) return -1;
    }
    *bias_out = bias; *entry_out = eh.entry + bias;
    return 0;
}
/* map the image + build the initial stack in the CURRENT address space (the caller switched to the new one). 0 or -1. */
static int elf_build(elfinfo_t *e, rd_fn rd, void *ctx, const char *name, const char *const *argv, int argc, const char *const *envp, int envc,
                     uint64_t *entry_out, uint64_t *sp_out) {
    ehdr_t *eh = &e->eh; phdr_t *ph = e->ph; uint64_t bias = e->bias, top = USER_BASE + USER_SIZE;
    for (int i = 0; i < eh->phnum; i++) {
        if (ph[i].type != 1 || !ph[i].filesz) continue;
        if (rd_full(rd, ctx, (uint32_t)ph[i].off, (void *)(uintptr_t)(ph[i].vaddr + bias), (uint32_t)ph[i].filesz) < 0) return -1;
    }
    uint64_t interp_bias = 0, interp_entry = 0;
    if (e->interp[0] && load_interp(e->interp, &interp_bias, &interp_entry) < 0) return -1;
    uint64_t phdr_va = 0;
    for (int i = 0; i < eh->phnum; i++)
        if (ph[i].type == 1 && eh->phoff >= ph[i].off && eh->phoff < ph[i].off + ph[i].filesz) { phdr_va = ph[i].vaddr + (eh->phoff - ph[i].off) + bias; break; }
    /* initial stack: strings at the top, then auxv, envp, argv, argc (16-byte aligned) */
    uint64_t sp = top - 16;
    char *s = (char *)(uintptr_t)sp;
    uint64_t av[40], ev[40], plat, rndp, execfn;
    if (argc > 38 || envc > 38) return -1;
    for (int i = envc - 1; i >= 0; i--) { size_t l = strlen(envp[i]) + 1; s -= l; memcpy(s, envp[i], l); ev[i] = (uint64_t)(uintptr_t)s; }
    for (int i = argc - 1; i >= 0; i--) { size_t l = strlen(argv[i]) + 1; s -= l; memcpy(s, argv[i], l); av[i] = (uint64_t)(uintptr_t)s; }
    size_t nl = strlen(name) + 1; s -= nl; memcpy(s, name, nl); execfn = (uint64_t)(uintptr_t)s;
    s -= 7; memcpy(s, "x86_64", 7); plat = (uint64_t)(uintptr_t)s;
    s -= 16; if (secure_random_fill((uint8_t *)s, 16) != 16) return -1; rndp = (uint64_t)(uintptr_t)s;
    uint64_t aux[][2] = { {3, phdr_va}, {4, sizeof(phdr_t)}, {5, eh->phnum}, {6, 4096}, {7, interp_bias}, {8, 0}, {9, eh->entry + bias}, {11, 0}, {12, 0}, {13, 0}, {14, 0},
                          {15, plat}, {16, 0}, {17, 100}, {23, 0}, {25, rndp}, {26, 0}, {31, execfn}, {0, 0} };
    uint64_t nwords = 1 + (uint64_t)(argc + 1) + (uint64_t)(envc + 1) + sizeof aux / 8;
    uint64_t base = ((uint64_t)(uintptr_t)s - nwords * 8) & ~15ull;
    uint64_t *w = (uint64_t *)(uintptr_t)base; int k = 0;
    w[k++] = (uint64_t)argc;
    for (int i = 0; i < argc; i++) w[k++] = av[i];
    w[k++] = 0;
    for (int i = 0; i < envc; i++) w[k++] = ev[i];
    w[k++] = 0;
    for (size_t i = 0; i < sizeof aux / sizeof aux[0]; i++) { w[k++] = aux[i][0]; w[k++] = aux[i][1]; }
    *entry_out = e->interp[0] ? interp_entry : eh->entry + bias; *sp_out = base;
    return 0;
}

static bool embedded_find(const char *name, const uint8_t **s, const uint8_t **e);

/* resolve a path (embedded test program or VFS file) into a reader */
static int image_open(const char *raw, image_t *im) {
    const char *n = raw; while (*n == '/') n++;
    const uint8_t *s0, *e0;
    if (embedded_find(n, &s0, &e0)) { im->m.img = s0; im->m.len = (uint32_t)(e0 - s0); im->size = im->m.len; im->rd = mem_rd; im->ctx = &im->m; return 0; }
    if (strlen(n) > 31) return -ENAMETOOLONG;
    uint32_t size = 0; bool dir = false;
    if (vfs_stat(n, &size, &dir) < 0) return -ENOENT;
    if (dir) return -EACCES;
    memcpy(im->path, n, strlen(n) + 1); im->size = size; im->rd = file_rd; im->ctx = im->path;
    return 0;
}

static int64_t do_fork(regs_t *r, bool vfork, uint64_t newsp) {
    proc_t *par = curp(), *c = proc_create(par);
    if (!c) return -EAGAIN;
    c->as = vmm_space_clone(par->as);
    if (!c->as) { proc_discard(c); return -ENOMEM; }
    for (int i = 0; i < LX_MAXFD; i++) { c->grp->fds[i] = par->grp->fds[i]; if (c->grp->fds[i]) c->grp->fds[i]->refs++; }
    c->grp->cloexec = par->grp->cloexec; c->grp->brk_base = par->grp->brk_base; c->grp->brk = par->grp->brk; c->grp->brk_limit = par->grp->brk_limit; c->fs_base = rdmsr(0xC0000100);
    memcpy(c->name, par->name, sizeof c->name);
    __asm__ volatile("fxsave %0" : "=m"(*(uint8_t (*)[512])par->fx));
    memcpy(c->fx, par->fx, 512);
    regs_t f = *r; f.rax = 0;                                                  /* the child returns 0 from fork() */
    if (newsp) f.rsp = newsp;
    int pid = c->pid;
    if (vfork) { c->vparent = par; par->vfork_wait = 1; }                      // CLONE_VFORK: parent sleeps until the child execs or exits (child has a COW copy, not the parent's memory)
    proc_start(c, &f);
    while (vfork && par->vfork_wait) proc_block_on(&par->vfork_wait);
    return pid;
}

static char kargs[8192]; static const char *kav[40], *kev[40];
static int collect_strs(uint64_t uarr, const char **out, int max, int *n, int *used) {
    *n = 0; if (!uarr) return 0;
    for (;;) {
        if (!uok(uarr + (uint64_t)*n * 8, 8, false)) return -EFAULT;
        uint64_t sp = ((const uint64_t *)(uintptr_t)uarr)[*n];
        if (!sp) return 0;
        if (*n >= max) return -E2BIG;
        int l = ustr(sp, kargs + *used, (int)sizeof kargs - *used); if (l < 0) return l == -ENAMETOOLONG ? -E2BIG : l;
        out[(*n)++] = kargs + *used; *used += l + 1;
    }
}
static int64_t do_execve(regs_t *r, uint64_t upath, uint64_t uargv, uint64_t uenvp) {
    proc_t *p = curp(); image_t im; char path[96];
    int e = ustr(upath, path, sizeof path); if (e < 0) return e;
    if (!e) return -ENOENT;
    if ((e = image_open(path, &im)) < 0) return e;
    int argc, envc, used = 0;
    if ((e = collect_strs(uargv, kav, 38, &argc, &used)) < 0) return e;
    if ((e = collect_strs(uenvp, kev, 38, &envc, &used)) < 0) return e;
    static elfinfo_t ei;
    int pr = elf_prepare(im.rd, im.ctx, &ei, im.size);
    if (pr == -1) return -EIO;
    if (pr < 0) { kprintf("[linux] execve %s: %s\n", path, linux_strerr(pr)); return -ENOEXEC; }
    vm_space_t *old = p->as, *ns = vmm_space_new(); if (!ns) return -ENOMEM;
    uint64_t entry, sp;
    p->as = ns; vmm_switch(ns);
    if (elf_build(&ei, im.rd, im.ctx, path, argc ? kav : (const char *const[]){ path }, argc ? argc : 1, kev, envc, &entry, &sp) < 0) {
        p->as = old; vmm_switch(old); vmm_space_destroy(ns); return -EIO;
    }
    vmm_space_destroy(old);                                                    /* point of no return passed */
    proc_vfork_release(p);                                                     /* vfork parent may continue now */
    for (int i = 0; i < LX_MAXFD; i++) if ((p->grp->cloexec >> i) & 1 && p->grp->fds[i]) { lfd_put(p->grp->fds[i]); p->grp->fds[i] = NULL; }
    p->grp->cloexec = 0;
    for (int i = 0; i < 65; i++) if (p->grp->sa[i].handler != 1) memset(&p->grp->sa[i], 0, sizeof p->grp->sa[i]);
    p->sig_pending = 0; p->alt_size = 0; p->alt_sp = 0; p->alt_flags = 0;
    p->grp->brk_base = p->grp->brk = (ei.hi + 4095) & ~4095ull; p->grp->brk_limit = USER_BASE + USER_SIZE - STACK_RESERVE;
    p->fs_base = 0; wrmsr(0xC0000100, 0);
    memcpy(p->fx, proc_fx_init, 512); __asm__ volatile("fxrstor %0" : : "m"(*(const uint8_t (*)[512])proc_fx_init));
    size_t nl = strlen(path); if (nl > 31) nl = 31; memcpy(p->name, path, nl); p->name[nl] = 0;
    memset(r, 0, offsetof(regs_t, int_no));                                    /* no register values survive exec */
    r->rip = entry; r->rsp = sp; r->cs = 0x1B; r->ss = 0x23; r->rflags = 0x202;
    return 0;
}

static int linux_exec(const char *name, rd_fn rd, void *ctx, uint32_t file_len, uint32_t *code) {
    if (!lx_ok_cpu) return -5;
    if (!lx_rdrand) return -6;
    uint32_t frames_before = pmm_free_count();
    static elfinfo_t ei;
    int pr = elf_prepare(rd, ctx, &ei, file_len); if (pr < 0) return pr;
    vfs_reset();
    cap_n = 0; cap[0] = 0; lx_syscalls = 0; nmiss = 0;
    proc_t *p = proc_create(NULL); if (!p) return -1;
    p->as = vmm_space_new(); if (!p->as) { proc_discard(p); return -1; }
    const char *envs[8] = { "PATH=/", "HOME=/", "TERM=dumb", "SAAROS=1" }; int ne = 4 + theme_env(envs + 4, 4);   /* + SAAROS_ACCENT_COLOR ... (opt-in tokens) */
    const char *av[1] = { name };
    uint64_t entry, sp;
    vmm_switch(p->as);
    int br = elf_build(&ei, rd, ctx, name, av, 1, envs, ne, &entry, &sp);
    vmm_switch(NULL);
    if (br < 0) { proc_discard(p); vfs_reset(); return -1; }
    p->grp->brk_base = p->grp->brk = (ei.hi + 4095) & ~4095ull; p->grp->brk_limit = USER_BASE + USER_SIZE - STACK_RESERVE;
    { size_t nl = strlen(name); if (nl > 31) nl = 31; memcpy(p->name, name, nl); p->name[nl] = 0; }
    fds_init(p);
    regs_t f; memset(&f, 0, sizeof f); f.rip = entry; f.rsp = sp; f.cs = 0x1B; f.ss = 0x23; f.rflags = 0x202;
    proc_start(p, &f);
    lx_active = true;
    proc_run_root(p, code);                                                    /* returns when pid 1 has exited; everything left is killed and reaped */
    lx_active = false;
    wrmsr(0xC0000100, 0);
    vfs_reset(); vmm_switch(NULL);
    kprintf("[linux] process table empty, free frames %u -> %u (%s)\n", frames_before, pmm_free_count(), frames_before == pmm_free_count() ? "no leak" : "LEAK");
    __asm__ volatile("sti");
    return 0;
}

#define LXEXT(n) extern uint8_t lx_##n##_start[], lx_##n##_end[];
LXEXT(lxhello) LXEXT(lxsegv) LXEXT(lxabort) LXEXT(lxargs) LXEXT(lxfork) LXEXT(lxexec) LXEXT(lxpipe) LXEXT(lxmulti) LXEXT(lxcow) LXEXT(lxthread) LXEXT(lxsig) LXEXT(lxabi) LXEXT(lxnice) LXEXT(lxdyn) LXEXT(ld_so) LXEXT(libc_so) LXEXT(libplug_so)
static const struct { const char *name; const uint8_t *s, *e; } lxprogs[] = {
    { "lxhello", lx_lxhello_start, lx_lxhello_end }, { "lxsegv", lx_lxsegv_start, lx_lxsegv_end }, { "lxabort", lx_lxabort_start, lx_lxabort_end },
    { "lxargs", lx_lxargs_start, lx_lxargs_end }, { "lxfork", lx_lxfork_start, lx_lxfork_end }, { "lxexec", lx_lxexec_start, lx_lxexec_end },
    { "lxnice", lx_lxnice_start, lx_lxnice_end }, { "lxpipe", lx_lxpipe_start, lx_lxpipe_end }, { "lxmulti", lx_lxmulti_start, lx_lxmulti_end }, { "lxcow", lx_lxcow_start, lx_lxcow_end }, { "lxthread", lx_lxthread_start, lx_lxthread_end }, { "lxsig", lx_lxsig_start, lx_lxsig_end }, { "lxabi", lx_lxabi_start, lx_lxabi_end }, { "lxdyn", lx_lxdyn_start, lx_lxdyn_end },
    { "lib64/ld-linux-x86-64.so.2", lx_ld_so_start, lx_ld_so_end }, { "lib/x86_64-linux-gnu/libc.so.6", lx_libc_so_start, lx_libc_so_end }, { "lib/libplug.so", lx_libplug_so_start, lx_libplug_so_end },
};
static bool embedded_find(const char *name, const uint8_t **s, const uint8_t **e) {
    for (size_t i = 0; i < sizeof lxprogs / sizeof lxprogs[0]; i++) if (!strcmp(name, lxprogs[i].name)) { *s = lxprogs[i].s; *e = lxprogs[i].e; return true; }
    return false;
}
const char *linux_prog_name(int i) { return (i >= 0 && (size_t)i < sizeof lxprogs / sizeof lxprogs[0]) ? lxprogs[i].name : NULL; }

int linux_run_prog(const char *name, uint32_t *code) {
    for (size_t i = 0; i < sizeof lxprogs / sizeof lxprogs[0]; i++) {
        if (strcmp(name, lxprogs[i].name)) continue;
        mem_src_t m = { lxprogs[i].s, (uint32_t)(lxprogs[i].e - lxprogs[i].s) };
        return linux_exec(name, mem_rd, &m, m.len, code);
    }
    return -1;
}
int linux_run_file(const char *path, uint32_t *code) {
    uint32_t size = 0; bool dir = false;
    if (vfs_stat(path, &size, &dir) < 0 || dir) return -1;
    return linux_exec(path, file_rd, (void *)path, size, code);
}

/* self-test hook: would this image be accepted by the loader's validation? 0 = yes, <0 = the linux_strerr() code */
int linux_elf_check(const uint8_t *img, uint32_t len) {
    static elfinfo_t ei; mem_src_t m = { img, len };
    return elf_prepare(mem_rd, &m, &ei, len);
}
