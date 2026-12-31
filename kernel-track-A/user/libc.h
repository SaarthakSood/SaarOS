#pragma once
/* SaarOS user-mode C library subset (header-only, one program = one translation unit).
 * malloc family over SYS_SBRK, string/memory routines, snprintf, strtok_r, and a buffered FILE layer over file descriptors.
 * Needs these hooks (lib.h provides them; the host test provides mocks):
 *   lc_sbrk(int) -> old break or (void*)-1,  lc_open(name, flags), lc_close(fd), lc_read(fd,buf,n), lc_write(fd,buf,n), lc_lseek(fd,off,whence) */
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#define LC_FN static __attribute__((unused))

#ifndef NULL
#define NULL ((void *)0)
#endif

/* ---------------- memory / strings ---------------- */
LC_FN void *memset(void *d, int c, size_t n) { unsigned char *p = d; while (n--) *p++ = (unsigned char)c; return d; }
LC_FN void *memcpy(void *d, const void *s, size_t n) { unsigned char *p = d; const unsigned char *q = s; while (n--) *p++ = *q++; return d; }
LC_FN void *memmove(void *d, const void *s, size_t n) {
    unsigned char *p = d; const unsigned char *q = s;
    if (p < q) while (n--) *p++ = *q++;
    else { p += n; q += n; while (n--) *--p = *--q; }
    return d;
}
LC_FN int memcmp(const void *a, const void *b, size_t n) {
    const unsigned char *p = a, *q = b;
    for (; n; n--, p++, q++) if (*p != *q) return *p - *q;
    return 0;
}
LC_FN size_t strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
LC_FN int strcmp(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return (unsigned char)*a - (unsigned char)*b; }
LC_FN int strncmp(const char *a, const char *b, size_t n) {
    for (; n; n--, a++, b++) { if (*a != *b) return (unsigned char)*a - (unsigned char)*b; if (!*a) return 0; }
    return 0;
}
LC_FN char *strcpy(char *d, const char *s) { char *r = d; while ((*d++ = *s++)) ; return r; }
LC_FN char *strchr(const char *s, int c) { for (; ; s++) { if (*s == (char)c) return (char *)s; if (!*s) return NULL; } }
LC_FN size_t strspn(const char *s, const char *set) { size_t n = 0; while (s[n] && strchr(set, s[n])) n++; return n; }
LC_FN size_t strcspn(const char *s, const char *set) { size_t n = 0; while (s[n] && !strchr(set, s[n])) n++; return n; }
LC_FN char *strtok_r(char *s, const char *delim, char **save) {
    if (!s) s = *save;
    if (!s) return NULL;
    s += strspn(s, delim);
    if (!*s) { *save = NULL; return NULL; }
    char *tok = s;
    s += strcspn(s, delim);
    if (*s) { *s = 0; *save = s + 1; } else *save = NULL;
    return tok;
}

/* ---------------- malloc: first-fit free list, split + coalesce, grows through sbrk ---------------- */
typedef struct lc_blk { size_t size; int free; struct lc_blk *next; } lc_blk_t;   /* header rounds up to 32 bytes on x86_64 -> payload stays 16-byte aligned */
#define LC_HDR ((sizeof(lc_blk_t) + 15) & ~(size_t)15)
LC_FN lc_blk_t *lc_head, *lc_tail;

LC_FN size_t lc_round(size_t n) { return (n + 15) & ~(size_t)15; }
LC_FN lc_blk_t *lc_grow(size_t n) {
    size_t total = LC_HDR + n;
    void *p = lc_sbrk((int)total);
    if (p == (void *)-1) return NULL;
    lc_blk_t *b = p;
    b->size = n; b->free = 0; b->next = NULL;
    if (lc_tail) lc_tail->next = b; else lc_head = b;
    lc_tail = b;
    return b;
}
LC_FN void *malloc(size_t n) {
    if (!n || n > 0x7FFFF000u) return NULL;                         /* lc_grow passes an int to sbrk: refuse sizes that would wrap */
    n = lc_round(n);
    for (lc_blk_t *b = lc_head; b; b = b->next) {
        if (!b->free || b->size < n) continue;
        if (b->size >= n + LC_HDR + 16) {                          /* split */
            lc_blk_t *r = (lc_blk_t *)((char *)b + LC_HDR + n);
            r->size = b->size - n - LC_HDR; r->free = 1; r->next = b->next;
            b->size = n; b->next = r;
            if (lc_tail == b) lc_tail = r;
        }
        b->free = 0;
        return (char *)b + LC_HDR;
    }
    lc_blk_t *b = lc_grow(n);
    return b ? (char *)b + LC_HDR : NULL;
}
LC_FN void free(void *p) {
    if (!p) return;
    lc_blk_t *b = (lc_blk_t *)((char *)p - LC_HDR);
    b->free = 1;
    for (lc_blk_t *c = lc_head; c; ) {                              /* merge neighbouring free blocks that are adjacent in memory */
        if (c->free && c->next && c->next->free && (char *)c + LC_HDR + c->size == (char *)c->next) {
            if (lc_tail == c->next) lc_tail = c;
            c->size += LC_HDR + c->next->size; c->next = c->next->next;
        } else c = c->next;
    }
}
LC_FN void *calloc(size_t a, size_t b) {
    if (a && b > (size_t)-1 / a) return NULL;
    void *p = malloc(a * b);
    if (p) memset(p, 0, a * b);
    return p;
}
LC_FN void *realloc(void *p, size_t n) {
    if (!p) return malloc(n);
    if (!n) { free(p); return NULL; }
    lc_blk_t *b = (lc_blk_t *)((char *)p - LC_HDR);
    if (b->size >= n) return p;
    void *q = malloc(n);
    if (!q) return NULL;
    memcpy(q, p, b->size);
    free(p);
    return q;
}

/* ---------------- formatted output: %d %i %u %x %X %c %s %p %% with flags '-' '0', width, 'l' ignored ---------------- */
LC_FN int vsnprintf(char *buf, size_t cap, const char *fmt, va_list ap) {
    size_t n = 0;
#define LC_PUT(ch) do { if (cap && n + 1 < cap) buf[n] = (char)(ch); n++; } while (0)
    for (; *fmt; fmt++) {
        if (*fmt != '%') { LC_PUT(*fmt); continue; }
        fmt++;
        int left = 0, zero = 0, width = 0;
        for (; *fmt == '-' || *fmt == '0'; fmt++) { if (*fmt == '-') left = 1; else zero = 1; }
        while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');
        int lng = 0;
        while (*fmt == 'l' || *fmt == 'z') { lng = 1; fmt++; }                 /* l, ll, z: 64-bit */
        char tmp[34]; const char *s = tmp; int len = 0, neg = 0;
        switch (*fmt) {
        case 'd': case 'i': {
            long v = lng ? va_arg(ap, long) : va_arg(ap, int); unsigned long u = (unsigned long)v;
            if (v < 0) { neg = 1; u = 0ul - u; }
            do { tmp[33 - len++] = (char)('0' + u % 10); u /= 10; } while (u);
            s = tmp + 34 - len; break;
        }
        case 'u': { unsigned long u = lng ? va_arg(ap, unsigned long) : va_arg(ap, unsigned); do { tmp[33 - len++] = (char)('0' + u % 10); u /= 10; } while (u); s = tmp + 34 - len; break; }
        case 'x': case 'X': case 'p': {
            unsigned long u = (*fmt == 'p') ? (unsigned long)(uintptr_t)va_arg(ap, void *) : lng ? va_arg(ap, unsigned long) : va_arg(ap, unsigned);
            const char *dg = (*fmt == 'X') ? "0123456789ABCDEF" : "0123456789abcdef";
            do { tmp[33 - len++] = dg[u & 15]; u >>= 4; } while (u);
            s = tmp + 34 - len; break;
        }
        case 'c': tmp[0] = (char)va_arg(ap, int); s = tmp; len = 1; break;
        case 's': s = va_arg(ap, const char *); if (!s) s = "(null)"; len = (int)strlen(s); break;
        case '%': tmp[0] = '%'; s = tmp; len = 1; break;
        case 0: fmt--; continue;
        default: tmp[0] = '%'; tmp[1] = *fmt; s = tmp; len = 2; break;
        }
        int total = len + neg, pad = width > total ? width - total : 0;
        if (!left && !zero) while (pad--) LC_PUT(' ');
        if (neg) LC_PUT('-');
        if (!left && zero) while (pad--) LC_PUT('0');
        for (int i = 0; i < len; i++) LC_PUT(s[i]);
        if (left) while (pad--) LC_PUT(' ');
    }
    if (cap) buf[n < cap ? n : cap - 1] = 0;
#undef LC_PUT
    return (int)n;
}
LC_FN int snprintf(char *buf, size_t cap, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int r = vsnprintf(buf, cap, fmt, ap);
    va_end(ap);
    return r;
}

/* ---------------- FILE: buffered streams over file descriptors ---------------- */
#define LC_O_RDONLY 0
#define LC_O_WRONLY 1
#define LC_O_RDWR   2
#define LC_O_CREAT  0x40
#define LC_O_TRUNC  0x200
#define LC_O_APPEND 0x400
#ifndef SEEK_SET
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#endif
#ifndef EOF
#define EOF (-1)
#endif
#define LC_BUFSZ 512
typedef struct { int fd; int mode; int err, eof; unsigned rpos, rlen, wlen; unsigned char buf[LC_BUFSZ]; } FILE;   /* mode: 1 read, 2 write, 3 both */

LC_FN int fflush(FILE *f) {
    if (!f) return EOF;
    if (f->wlen) {
        int w = lc_write(f->fd, f->buf, f->wlen);
        if (w != (int)f->wlen) { f->err = 1; f->wlen = 0; return EOF; }
        f->wlen = 0;
    }
    return 0;
}
LC_FN FILE *fopen(const char *path, const char *mode) {
    int fl, m;
    int plus = strchr(mode, '+') != NULL;
    switch (mode[0]) {
    case 'r': fl = plus ? LC_O_RDWR : LC_O_RDONLY; m = plus ? 3 : 1; break;
    case 'w': fl = (plus ? LC_O_RDWR : LC_O_WRONLY) | LC_O_CREAT | LC_O_TRUNC; m = plus ? 3 : 2; break;
    case 'a': fl = (plus ? LC_O_RDWR : LC_O_WRONLY) | LC_O_CREAT | LC_O_APPEND; m = plus ? 3 : 2; break;
    default: return NULL;
    }
    int fd = lc_open(path, fl);
    if (fd < 0) return NULL;
    FILE *f = calloc(1, sizeof(FILE));
    if (!f) { lc_close(fd); return NULL; }
    f->fd = fd; f->mode = m;
    return f;
}
LC_FN int fclose(FILE *f) {
    if (!f) return EOF;
    int r = fflush(f);
    if (lc_close(f->fd) < 0) r = EOF;
    free(f);
    return r;
}
LC_FN size_t fwrite(const void *p, size_t sz, size_t cnt, FILE *f) {
    if (!f || !(f->mode & 2) || !sz || !cnt) return 0;
    if (f->rlen) { lc_lseek(f->fd, -(int)(f->rlen - f->rpos), SEEK_CUR); f->rpos = f->rlen = 0; }   /* drop read-ahead */
    const unsigned char *s = p; size_t total = sz * cnt, done = 0;
    while (done < total) {
        size_t room = LC_BUFSZ - f->wlen, c = total - done < room ? total - done : room;
        memcpy(f->buf + f->wlen, s + done, c);
        f->wlen += (unsigned)c; done += c;
        if (f->wlen == LC_BUFSZ && fflush(f) < 0) break;
    }
    return done / sz;
}
LC_FN size_t fread(void *p, size_t sz, size_t cnt, FILE *f) {
    if (!f || !(f->mode & 1) || !sz || !cnt) return 0;
    if (f->wlen && fflush(f) < 0) return 0;
    unsigned char *d = p; size_t total = sz * cnt, done = 0;
    while (done < total) {
        if (f->rpos == f->rlen) {
            int r = lc_read(f->fd, f->buf, LC_BUFSZ);
            if (r <= 0) { if (r == 0) f->eof = 1; else f->err = 1; break; }
            f->rpos = 0; f->rlen = (unsigned)r;
        }
        size_t c = f->rlen - f->rpos; if (c > total - done) c = total - done;
        memcpy(d + done, f->buf + f->rpos, c);
        f->rpos += (unsigned)c; done += c;
    }
    return done / sz;
}
LC_FN int fseek(FILE *f, long off, int whence) {
    if (!f || fflush(f) < 0) return -1;
    if (whence == SEEK_CUR) off -= (long)(f->rlen - f->rpos);      /* the kernel position is ahead of ours by the unread buffer */
    f->rpos = f->rlen = 0; f->eof = 0;
    return lc_lseek(f->fd, (int)off, whence) < 0 ? -1 : 0;
}
LC_FN long ftell(FILE *f) {
    if (!f) return -1;
    long p = lc_lseek(f->fd, 0, SEEK_CUR);
    if (p < 0) return -1;
    return p - (long)(f->rlen - f->rpos) + (long)f->wlen;
}
LC_FN int fputs(const char *s, FILE *f) { size_t n = strlen(s); return fwrite(s, 1, n, f) == n ? 0 : EOF; }
LC_FN int fgetc(FILE *f) { unsigned char c = 0; return fread(&c, 1, 1, f) == 1 ? c : EOF; }
LC_FN int fputc(int c, FILE *f) { unsigned char ch = (unsigned char)c; return fwrite(&ch, 1, 1, f) == 1 ? c : EOF; }
LC_FN char *fgets(char *s, int n, FILE *f) {
    int i = 0;
    while (i < n - 1) { int c = fgetc(f); if (c == EOF) break; s[i++] = (char)c; if (c == '\n') break; }
    if (!i) return NULL;
    s[i] = 0; return s;
}
LC_FN int feof(FILE *f) { return f->eof; }
LC_FN int ferror(FILE *f) { return f->err; }
