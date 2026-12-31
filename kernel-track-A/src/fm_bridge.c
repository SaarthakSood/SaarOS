/* Bridge: Rust saar_fm (rust-backends) over SaarFS/ram/ro through the kernel VFS. Weak refs: builds without the Rust lib get -1. */
#include "kernel.h"
#include "system.h"
#include "../../linux-track-B/rust-backends/include/saar_fm.h"
extern FmHandle *saar_fm_new_c(const SaarVfsOps *) __attribute__((weak));
extern char *saar_fm_search(FmHandle *, const char *, const char *, uint32_t) __attribute__((weak));
extern void saar_fm_free_string(char *) __attribute__((weak));

/* "/a/b" -> "a/b"; "/" -> ""; "/ram" -> "ram/" (virtual roots need the trailing slash) */
static const char *to_vfs(const char *p, char *b, size_t cap) {
    while (*p == '/') p++;
    size_t n = strlen(p); if (n >= cap - 1) n = cap - 2;
    memcpy(b, p, n); b[n] = 0;
    if (!strcmp(b, "ram") || !strcmp(b, "ro")) { b[n] = '/'; b[n + 1] = 0; }
    return b;
}
#define VP(p) char vb[96]; const char *v = to_vfs(p, vb, sizeof vb)
static int32_t o_stat(void *c, const char *p, SaarMeta *o) { (void)c; VP(p); uint32_t sz = 0; bool d = false;
    if (!*v) { o->kind = 1; o->size = 0; o->modified = 0; return 0; }
    if (vfs_stat(v, &sz, &d) < 0) return -1;
    o->kind = d; o->size = sz; o->modified = 0; return 0; }
static int32_t o_dir(void *c, const char *p, uint32_t i, char *name, size_t cap, SaarMeta *o) { (void)c; VP(p); vfs_dirent_t e;
    if (vfs_readdir_path(v, (int)i, &e) < 0) return 1;
    size_t n = strlen(e.name); if (n >= cap) return -9; memcpy(name, e.name, n + 1);
    o->kind = e.flags & 1; o->size = e.size; o->modified = 0; return 0; }
static int32_t o_read(void *c, const char *p, uint64_t off, uint8_t *b, size_t len, size_t *got) { (void)c; VP(p);
    int r = vfs_read_at(v, (uint32_t)off, b, (uint32_t)len); if (r < 0) return -8; *got = (size_t)r; return 0; }
static int32_t o_write(void *c, const char *p, const uint8_t *d, size_t len) { (void)c; VP(p);
    if (vfs_wopen(v, (uint32_t)len) < 0) return -8;
    if (len && vfs_wwrite(d, (uint32_t)len) < 0) { vfs_wclose(false); return -8; }
    return vfs_wclose(true) < 0 ? -8 : 0; }
static int32_t o_mkdir(void *c, const char *p) { (void)c; VP(p); return vfs_mkdir(v) < 0 ? -8 : 0; }
static int32_t o_rmf(void *c, const char *p) { (void)c; VP(p); return vfs_remove(v) < 0 ? -1 : 0; }
static int32_t o_rmd(void *c, const char *p) { (void)c; VP(p); return vfs_rmdir(v) < 0 ? -5 : 0; }
static int32_t o_ren(void *c, const char *a, const char *b) { (void)c; char b1[96], b2[96]; return vfs_rename(to_vfs(a, b1, 96), to_vfs(b, b2, 96)) < 0 ? -8 : 0; }
static const SaarVfsOps ops = { 0, o_stat, o_dir, o_read, o_write, o_mkdir, o_rmf, o_rmd, o_ren };

/* Recursive glob/substring search below `root`; out = one absolute path per line. Returns count, -1 if the engine is not linked. */
int fm_search(const char *root, const char *query, char *out, uint32_t cap) {
    static FmHandle *h;
    if (!saar_fm_new_c || !saar_fm_search || !saar_fm_free_string || cap < 2) return -1;
    if (!h && !(h = saar_fm_new_c(&ops))) return -1;
    char rb[100]; rb[0] = '/'; to_vfs(root, rb + 1, sizeof rb - 1); size_t rl = strlen(rb); if (rl > 1 && rb[rl - 1] == '/') rb[rl - 1] = 0;
    char *j = saar_fm_search(h, rb, query, 40);
    if (!j) return -1;
    uint32_t o = 0; int n = 0;                       /* JSON ["a","b"] -> lines (the writer escapes only " \ and control chars) */
    for (const char *p = j; *p; p++) {
        if (*p != '"') continue;
        for (p++; *p && *p != '"'; p++) { if (*p == '\\' && p[1]) p++; if (o + 2 >= cap) goto done; out[o++] = *p; }
        out[o++] = '\n'; n++;
        if (!*p) break;
    }
done: out[o] = 0; saar_fm_free_string(j); return n;
}
