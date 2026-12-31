#include "kernel.h"

typedef void (*put_fn)(char, void *);

static void vfmt(put_fn put, void *ctx, const char *f, va_list ap);

void kputc(char c) {
    vga_putc(c);
    if (c == '\n') serial_putc('\r');
    serial_putc(c);
}
void kputs(const char *s) { while (*s) kputc(*s++); }

static void put_screen(char c, void *ctx) { (void)ctx; kputc(c); }

typedef struct { char *buf; size_t n, len; } sbuf_t;
static void put_buf(char c, void *ctx) {
    sbuf_t *b = ctx;
    if (b->len + 1 < b->n) b->buf[b->len] = c;
    b->len++;
}

static void put_uint(put_fn put, void *ctx, uint64_t v, unsigned base, int width, char pad) {
    char buf[32]; int n = 0;
    if (v == 0) buf[n++] = '0';
    while (v) { buf[n++] = "0123456789abcdef"[v % base]; v /= base; }
    while (n < width && n < 32) buf[n++] = pad;
    while (n--) put(buf[n], ctx);
}

static void vfmt(put_fn put, void *ctx, const char *f, va_list ap) {
    for (; *f; f++) {
        if (*f != '%') { put(*f, ctx); continue; }
        f++;
        char pad = ' '; int width = 0, lng = 0;
        if (*f == '0') { pad = '0'; f++; }
        while (*f >= '0' && *f <= '9') width = width * 10 + (*f++ - '0');
        while (*f == 'l' || *f == 'z') { lng = 1; f++; }                    /* l, ll, z: 64-bit */
        switch (*f) {
        case 'd': {
            int64_t v = lng ? va_arg(ap, int64_t) : va_arg(ap, int);
            uint64_t u = (uint64_t)v;
            if (v < 0) { put('-', ctx); u = 0u - u; }
            put_uint(put, ctx, u, 10, width, pad); break;
        }
        case 'u': put_uint(put, ctx, lng ? va_arg(ap, uint64_t) : va_arg(ap, unsigned), 10, width, pad); break;
        case 'x': put_uint(put, ctx, lng ? va_arg(ap, uint64_t) : va_arg(ap, unsigned), 16, width, pad); break;
        case 'p': put('0', ctx); put('x', ctx); put_uint(put, ctx, (uint64_t)(uintptr_t)va_arg(ap, void *), 16, 16, '0'); break;
        case 'c': put((char)va_arg(ap, int), ctx); break;
        case 's': { const char *s = va_arg(ap, const char *); if (!s) s = "(null)"; while (*s) put(*s++, ctx); break; }
        case '%': put('%', ctx); break;
        case 0: return;
        default: put('%', ctx); put(*f, ctx);
        }
    }
}

void kprintf(const char *f, ...) {
    va_list ap; va_start(ap, f);
    vfmt(put_screen, NULL, f, ap);
    va_end(ap);
}

int ksnprintf(char *buf, size_t n, const char *f, ...) {
    sbuf_t b = { buf, n, 0 };
    va_list ap; va_start(ap, f);
    vfmt(put_buf, &b, f, ap);
    va_end(ap);
    if (n) buf[b.len < n ? b.len : n - 1] = 0;
    return (int)b.len;
}
