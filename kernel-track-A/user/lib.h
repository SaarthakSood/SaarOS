#pragma once
/* SaarOS user-mode "libc": syscall wrappers. ABI (x86_64, int 0x80): rax = number, rbx rcx rdx rsi rdi = args, result in rax. */
enum { SYS_EXIT = 0, SYS_WRITE = 1, SYS_TICKS = 2, SYS_SLEEP = 3 };

static inline long syscall3(long n, long a, long b, long c) {
    long r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "b"(a), "c"(b), "d"(c) : "memory");
    return r;
}
static inline unsigned slen(const char *s) { unsigned n = 0; while (s[n]) n++; return n; }
static inline int  write(const char *s, unsigned n) { return syscall3(SYS_WRITE, (long)s, (long)n, 0); }
static inline void puts(const char *s) { write(s, slen(s)); }
static inline unsigned ticks(void) { return (unsigned)syscall3(SYS_TICKS, 0, 0, 0); }
static inline void sleep_ms(unsigned ms) { syscall3(SYS_SLEEP, (long)ms, 0, 0); }
static inline void putnum(unsigned v) {
    char b[12]; int i = 11; b[i] = 0;
    do { b[--i] = (char)('0' + v % 10); v /= 10; } while (v);
    puts(&b[i]);
}

/* ---- GUI + files ---- */
#define RGB(r, g, b) (((r) << 16) | ((g) << 8) | (b))
typedef struct { int type, a, b, c; } event_t;
enum { EV_NONE = 0, EV_KEY = 1, EV_MOUSE_DOWN = 2, EV_MOUSE_UP = 3, EV_CLOSE = 4, EV_MOUSE_MOVE = 5, EV_MOUSE_RIGHT = 6 };
/* font faces (Inter): body 14px, bold 14px, large 22px, display 38px; line heights below */
enum { FACE_BODY = 0, FACE_BOLD = 1, FACE_LARGE = 2, FACE_DISPLAY = 3 };
static const int FACE_H[4] = { 18, 18, 28, 47 };
enum { SYS_WIN_CREATE = 4, SYS_FILL_RECT = 5, SYS_DRAW_TEXT = 6, SYS_GET_EVENT = 7, SYS_TEXT_WIDTH = 8, SYS_FILL_ROUND = 12,
       SYS_FILE_WRITE = 9, SYS_FILE_READ = 10, SYS_FILE_LIST = 11 };

static inline long syscall5(long n, long a, long b, long c, long d, long e) {
    long r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "b"(a), "c"(b), "d"(c), "S"(d), "D"(e) : "memory");
    return r;
}
static inline int  win_create(int w, int h, const char *title) { return syscall3(SYS_WIN_CREATE, w, h, (long)title); }
static inline void fill_rect(int x, int y, int w, int h, unsigned color) { syscall5(SYS_FILL_RECT, x, y, w, h, (long)color); }
enum { SYS_BLIT = 32 };
static inline void blit_argb(int x, int y, int w, int h, const unsigned *px) { syscall5(SYS_BLIT, x, y, ((long)w << 16) | h, (long)px, 0); }
static inline void draw_text(int x, int y, const char *s, unsigned color, int face) { syscall5(SYS_DRAW_TEXT, x, y, (long)s, (long)color, face); }
static inline void fill_round(int x, int y, int w, int h, int radius, unsigned color) { syscall5(SYS_FILL_ROUND, x, y, w, h, (radius << 24) | (long)(color & 0xFFFFFF)); }
static inline int  text_width8(const char *s, int face) { return syscall3(SYS_TEXT_WIDTH, (long)s, face, 0); }   /* 1/8 px units */
static inline int  text_width(const char *s, int face) { return (text_width8(s, face) + 4) >> 3; }
static inline int  get_event(event_t *e, int block) { return syscall3(SYS_GET_EVENT, (long)e, block, 0); }
static inline int  file_write(const char *name, const void *data, unsigned len) { return syscall3(SYS_FILE_WRITE, (long)name, (long)data, (long)len); }
static inline int  file_read(const char *name, void *buf, unsigned max) { return syscall3(SYS_FILE_READ, (long)name, (long)buf, (long)max); }
static inline int  file_list(int idx, char *name32) { return syscall3(SYS_FILE_LIST, idx, (long)name32, 0); }

/* tiny string helpers for building labels */
static inline int put_str(char *d, int i, const char *s) { while (*s) d[i++] = *s++; d[i] = 0; return i; }
static inline int put_num(char *d, int i, int v) {
    char t[12]; int n = 0; unsigned u = (unsigned)v;
    if (v < 0) { d[i++] = '-'; u = 0u - u; }
    do { t[n++] = (char)('0' + u % 10); u /= 10; } while (u);
    while (n) d[i++] = t[--n];
    d[i] = 0;
    return i;
}

/* ---------------- v8: file descriptors, heap, hardware control, and the libc subset ---------------- */
enum { SYS_OPEN = 13, SYS_CLOSE = 14, SYS_READ = 15, SYS_WRITEFD = 16, SYS_LSEEK = 17, SYS_SBRK = 18, SYS_HW = 19, SYS_READDIR = 20, SYS_MMAP = 21, SYS_MUNMAP = 22, SYS_MPROTECT = 23, SYS_WALLPAPER = 24, SYS_DIR = 31 };
enum { PROT_NONE = 0, PROT_READ = 1, PROT_WRITE = 2 };
enum { HW_SHUTDOWN = 1, HW_REBOOT = 2, HW_MEM_FREE_KIB = 3, HW_MEM_TOTAL_KIB = 4, HW_UPTIME_MS = 5, HW_MOUSE_SENS_GET = 6,
       HW_MOUSE_SENS_SET = 7, HW_CPU_USAGE = 8, HW_CPU_SLEEP = 9, HW_NPROCS = 10, HW_DISPLAY_W = 11, HW_DISPLAY_H = 12, HW_ACCENT = 13,
       HW_RODISK_COUNT = 14, HW_RODISK_MOUNTED = 15, HW_RODISK_MOUNT = 16, HW_RODISK_UNMOUNT = 17,
       HW_KBD_LAYOUT_GET = 18, HW_KBD_LAYOUT_SET = 19,
       HW_DISPLAY_MODE_COUNT = 20, HW_DISPLAY_MODE_AT = 21, HW_DISPLAY_MODE_SET = 22, HW_THEME = 23,
       HW_DISK_READ_KIB = 24, HW_NET_BYTES_KIB = 25 };
static inline void *lc_sbrk(int inc) { return (void *)syscall3(SYS_SBRK, inc, 0, 0); }
static inline int lc_open(const char *n, int fl) { return syscall3(SYS_OPEN, (long)n, fl, 0); }
static inline int lc_close(int fd) { return syscall3(SYS_CLOSE, fd, 0, 0); }
static inline int lc_read(int fd, void *b, unsigned n) { return syscall3(SYS_READ, fd, (long)b, (long)n); }
static inline int lc_write(int fd, const void *b, unsigned n) { return syscall3(SYS_WRITEFD, fd, (long)b, (long)n); }
static inline int lc_lseek(int fd, int off, int wh) { return syscall3(SYS_LSEEK, fd, off, wh); }
static inline int readdir_idx(int idx, char *name32) { return syscall3(SYS_READDIR, idx, (long)name32, 0); }
typedef struct { char name[32]; unsigned size, flags; } fs_dirent_t;
static inline int fs_dir(int op, const char *path, int idx, fs_dirent_t *out) { return syscall5(SYS_DIR, op, (long)path, idx, (long)out, 0); }
/* v8.12 file-manager syscalls (SYS_DIR ops 4-13). All return < 0 on failure; fs_lasterr() says why. */
typedef struct { unsigned files, dirs, bytes, sectors, max_len; } fs_tree_t;
typedef struct { unsigned state, readonly, total_sectors, free_sectors, largest_free, used_entries, max_entries, files, dirs, data_bytes, reserved_sectors, inplace_writes; } fs_info_u;
static inline int fs_copy2(const char *a, const char *b, int overwrite) { return syscall5(SYS_DIR, 4, (long)a, overwrite, (long)b, 0); }
static inline int fs_move2(const char *a, const char *b) { return syscall5(SYS_DIR, 5, (long)a, 0, (long)b, 0); }
static inline int fs_rmtree(const char *p) { return syscall5(SYS_DIR, 6, (long)p, 0, 0, 0); }
static inline int fs_tstat(const char *p, fs_tree_t *t) { return syscall5(SYS_DIR, 7, (long)p, 0, (long)t, 0); }
static inline int fs_lasterr(void) { return syscall5(SYS_DIR, 8, 0, 0, 0, 0); }
static inline int fs_errtxt(int code, char *buf64) { return syscall5(SYS_DIR, 9, 0, code, (long)buf64, 0); }
static inline int fs_infoq(fs_info_u *i) { return syscall5(SYS_DIR, 10, 0, 0, (long)i, 0); }
static inline int fs_zip(const char (*paths)[32], int n, const char *zip) { return syscall5(SYS_DIR, 12, (long)paths, n, (long)zip, 0); }
static inline int fs_unzip(const char *zip, const char *dest, unsigned *out2) { return syscall5(SYS_DIR, 13, (long)zip, (long)out2, (long)dest, 0); }
enum { FSE_NOENT = 5, FSE_EXIST = 6, FSE_NOSPC = 11, FSE_TABLE_FULL = 10, FSE_NAMELEN = 4, FSE_INVAL = 13, FSE_RO = 2, FSE_BADARCHIVE = 17, FSE_UNSUPP = 16 };
static inline int hw_control(int op, int arg) { return syscall3(SYS_HW, op, arg, 0); }
static inline void *mmap(unsigned long len, int prot) { long r = syscall3(SYS_MMAP, (long)len, prot, 0); return r == -1 ? (void *)-1 : (void *)r; }
static inline int munmap(void *a, unsigned len) { return syscall3(SYS_MUNMAP, (long)a, (long)len, 0); }
static inline int mprotect(void *a, unsigned len, int prot) { return syscall3(SYS_MPROTECT, (long)a, (long)len, prot); }
/* wallpapers: index 0 = Aurora (built in), 1.. = images embedded in the kernel */
static inline int wall_count(void) { return (int)syscall3(SYS_WALLPAPER, 0, 0, 0); }
static inline int wall_current(void) { return (int)syscall3(SYS_WALLPAPER, 1, 0, 0); }
static inline int wall_set(int idx) { return (int)syscall3(SYS_WALLPAPER, 2, idx, 0); }
static inline int wall_mode(void) { return (int)syscall3(SYS_WALLPAPER, 4, 0, 0); }          /* 0 Fill, 1 Fit, 2 Stretch */
static inline int wall_set_mode(int m) { return (int)syscall3(SYS_WALLPAPER, 5, m, 0); }
static inline int wall_name(int idx, char *name32) { return (int)syscall3(SYS_WALLPAPER, 3, idx, (long)name32); }
#ifdef SAAR_USE_LIBC
#include "libc.h"
#endif
