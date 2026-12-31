#include "kernel.h"
#include "system.h"

/* ZIP support (PKWARE APPNOTE 6.3 subset). Create: STORE (no compression), files + folders, any disk size.
 * Extract: STORE and DEFLATE, folders restored, all-or-nothing (a failed extraction removes the new folder).
 * Not supported (reported, never silently skipped): encryption, ZIP64, multi-disk, other compression methods.
 * Entry names are restricted to SaarFS rules: 31-character paths, no spaces; unsafe names (.., absolute) are refused. */
#define ZMAX_ENT   96
#define ZSTAGE     65536u          /* largest DEFLATE entry we inflate (compressed and uncompressed side each) */

static uint32_t crc_tab[256]; static bool crc_ready;
static uint32_t crc32_upd(uint32_t c, const uint8_t *b, uint32_t n) {
    if (!crc_ready) { for (uint32_t i = 0; i < 256; i++) { uint32_t v = i; for (int k = 0; k < 8; k++) v = (v >> 1) ^ (0xEDB88320u & (0u - (v & 1u))); crc_tab[i] = v; } crc_ready = true; }
    c = ~c; for (uint32_t i = 0; i < n; i++) c = crc_tab[(c ^ b[i]) & 0xFF] ^ (c >> 8); return ~c;
}
static void p16(uint8_t *b, uint32_t *p, uint32_t v) { b[(*p)++] = (uint8_t)v; b[(*p)++] = (uint8_t)(v >> 8); }
static void p32(uint8_t *b, uint32_t *p, uint32_t v) { p16(b, p, v); p16(b, p, v >> 16); }
static uint32_t g16(const uint8_t *b) { return b[0] | ((uint32_t)b[1] << 8); }
static uint32_t g32(const uint8_t *b) { return g16(b) | (g16(b + 2) << 16); }

/* ================= create ================= */
typedef struct { char name[40]; char src[32]; uint32_t size, crc, off; bool dir; } zent_t;
static zent_t zent[ZMAX_ENT]; static int zn;
static uint8_t zchunk[1024];

static int z_add(const char *src, const char *name, int depth, const char *skip) {
    uint32_t size = 0; bool dir = false;
    if (depth > 12 || vfs_stat(src, &size, &dir) < 0) return -1;
    if (skip && !strcmp(src, skip)) return 0;                      /* never put the archive inside itself */
    if (zn >= ZMAX_ENT) return -2;
    zent_t *e = &zent[zn++]; memset(e, 0, sizeof *e);
    size_t nl = strlen(name); if (nl > 32) return -3;
    memcpy(e->name, name, nl); memcpy(e->src, src, strlen(src)); e->dir = dir; e->size = dir ? 0 : size;
    if (dir) { e->name[nl] = '/'; e->name[nl + 1] = 0; }
    if (!dir) {
        uint32_t crc = 0, off = 0;
        while (off < size) {
            int n = vfs_read_at(src, off, zchunk, size - off > sizeof zchunk ? (uint32_t)sizeof zchunk : size - off);
            if (n <= 0) return -4;
            crc = crc32_upd(crc, zchunk, (uint32_t)n); off += (uint32_t)n;
        }
        e->crc = crc;
        return 0;
    }
    vfs_dirent_t de;
    for (int i = 0; vfs_readdir_path(src, i, &de) == 0; i++) {
        char cs[32], cn[40]; size_t a = strlen(src), b = strlen(de.name), sl = (a && src[a - 1] != '/') ? 1 : 0;
        if (a + sl + b > 31 || nl + 1 + b > 32) return -3;
        memcpy(cs, src, a); if (sl) cs[a] = '/'; memcpy(cs + a + sl, de.name, b + 1);
        memcpy(cn, name, nl); cn[nl] = '/'; memcpy(cn + nl + 1, de.name, b + 1);
        int r = z_add(cs, cn, depth + 1, skip); if (r < 0) return r;
    }
    return 0;
}

int zip_create(const char (*paths)[32], int n, const char *zip_path) {
    zn = 0;
    if (n < 1 || n > 24) return -1;
    for (int i = 0; i < n; i++) {
        const char *base = paths[i]; for (const char *c = paths[i]; *c; c++) if (*c == '/') base = c + 1;
        for (int k = 0; k < i; k++) { const char *b2 = paths[k]; for (const char *c = paths[k]; *c; c++) if (*c == '/') b2 = c + 1; if (!strcmp(base, b2)) return -1; }
        int r = z_add(paths[i], base, 0, zip_path);
        if (r < 0) return r;
    }
    uint32_t total = 22;
    for (int i = 0; i < zn; i++) { uint32_t nl = (uint32_t)strlen(zent[i].name); total += 30 + nl + zent[i].size + 46 + nl; }
    if (vfs_wopen(zip_path, total) < 0) return -5;
    uint8_t h[64]; uint32_t p, off = 0; int rc = 0;
    for (int i = 0; i < zn && !rc; i++) {
        zent_t *e = &zent[i]; uint32_t nl = (uint32_t)strlen(e->name); p = 0; e->off = off;
        p32(h, &p, 0x04034B50u); p16(h, &p, 20); p16(h, &p, 0); p16(h, &p, 0); p16(h, &p, 0); p16(h, &p, 0x21);
        p32(h, &p, e->crc); p32(h, &p, e->size); p32(h, &p, e->size); p16(h, &p, nl); p16(h, &p, 0);
        if (vfs_wwrite(h, p) < 0 || vfs_wwrite(e->name, nl) < 0) { rc = -5; break; }
        off += p + nl;
        for (uint32_t o = 0; o < e->size && !rc; ) {
            uint32_t want = e->size - o > sizeof zchunk ? (uint32_t)sizeof zchunk : e->size - o;
            int r = vfs_read_at(e->src, o, zchunk, want);
            if (r != (int)want || vfs_wwrite(zchunk, want) < 0) rc = -5; else o += want;
        }
        off += e->size;
    }
    uint32_t cd_start = off;
    for (int i = 0; i < zn && !rc; i++) {
        zent_t *e = &zent[i]; uint32_t nl = (uint32_t)strlen(e->name); p = 0;
        p32(h, &p, 0x02014B50u); p16(h, &p, 20); p16(h, &p, 20); p16(h, &p, 0); p16(h, &p, 0); p16(h, &p, 0); p16(h, &p, 0x21);
        p32(h, &p, e->crc); p32(h, &p, e->size); p32(h, &p, e->size); p16(h, &p, nl); p16(h, &p, 0); p16(h, &p, 0);
        p16(h, &p, 0); p16(h, &p, 0); p32(h, &p, e->dir ? 0x10u : 0u); p32(h, &p, e->off);
        if (vfs_wwrite(h, p) < 0 || vfs_wwrite(e->name, nl) < 0) rc = -5;
        off += p + nl;
    }
    if (!rc) {
        p = 0; p32(h, &p, 0x06054B50u); p16(h, &p, 0); p16(h, &p, 0); p16(h, &p, (uint32_t)zn); p16(h, &p, (uint32_t)zn);
        p32(h, &p, off - cd_start); p32(h, &p, cd_start); p16(h, &p, 0);
        if (vfs_wwrite(h, p) < 0) rc = -5;
    }
    if (vfs_wclose(rc == 0) < 0) rc = -5;
    return rc ? -1 : zn;
}

/* ================= inflate (RFC 1951; the classic "puff" algorithm) ================= */
typedef struct { const uint8_t *src; uint32_t slen, spos; uint32_t bb; int bc; uint8_t *dst; uint32_t dlen, dpos; int err; } inf_t;
typedef struct { uint16_t cnt[16]; uint16_t sym[288]; } huff_t;
static int ibit(inf_t *s) { if (!s->bc) { if (s->spos >= s->slen) { s->err = 1; return 0; } s->bb = s->src[s->spos++]; s->bc = 8; } int b = (int)(s->bb & 1); s->bb >>= 1; s->bc--; return b; }
static uint32_t ibits(inf_t *s, int n) { uint32_t v = 0; for (int i = 0; i < n; i++) v |= (uint32_t)ibit(s) << i; return v; }
static void hbuild(huff_t *h, const uint8_t *len, int n) {
    uint16_t offs[16]; memset(h->cnt, 0, sizeof h->cnt);
    for (int i = 0; i < n; i++) h->cnt[len[i]]++;
    h->cnt[0] = 0; offs[1] = 0;
    for (int l = 1; l < 15; l++) offs[l + 1] = (uint16_t)(offs[l] + h->cnt[l]);
    for (int i = 0; i < n; i++) if (len[i]) h->sym[offs[len[i]]++] = (uint16_t)i;
}
static int hdecode(inf_t *s, const huff_t *h) {
    int code = 0, first = 0, index = 0;
    for (int l = 1; l <= 15; l++) {
        code |= ibit(s); int count = h->cnt[l];
        if (code - count < first) return h->sym[index + (code - first)];
        index += count; first += count; first <<= 1; code <<= 1;
        if (s->err) return -1;
    }
    return -1;
}
static const uint16_t lbase[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
static const uint8_t  lext[29]  = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
static const uint16_t dbase[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
static const uint8_t  dext[30]  = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };
static int icodes(inf_t *s, const huff_t *lc, const huff_t *dc) {
    for (;;) {
        int sym = hdecode(s, lc);
        if (sym < 0 || s->err) return -1;
        if (sym < 256) { if (s->dpos >= s->dlen) return -1; s->dst[s->dpos++] = (uint8_t)sym; }
        else if (sym == 256) return 0;
        else {
            sym -= 257; if (sym >= 29) return -1;
            uint32_t len = lbase[sym] + ibits(s, lext[sym]);
            int ds = hdecode(s, dc); if (ds < 0 || ds >= 30) return -1;
            uint32_t dist = dbase[ds] + ibits(s, dext[ds]);
            if (s->err || dist > s->dpos || len > s->dlen - s->dpos) return -1;
            for (uint32_t i = 0; i < len; i++) { s->dst[s->dpos] = s->dst[s->dpos - dist]; s->dpos++; }
        }
    }
}
static int inflate_buf(const uint8_t *src, uint32_t slen, uint8_t *dst, uint32_t dlen, uint32_t *outlen) {
    inf_t s; memset(&s, 0, sizeof s); s.src = src; s.slen = slen; s.dst = dst; s.dlen = dlen;
    static huff_t lc, dc; int last;
    do {
        last = ibit(&s); int type = (int)ibits(&s, 2);
        if (s.err) return -1;
        if (type == 0) {
            s.bc = 0;
            if (s.spos + 4 > s.slen) return -1;
            uint32_t len = g16(src + s.spos), nlen = g16(src + s.spos + 2); s.spos += 4;
            if (len != (~nlen & 0xFFFF) || s.spos + len > s.slen || len > s.dlen - s.dpos) return -1;
            memcpy(dst + s.dpos, src + s.spos, len); s.spos += len; s.dpos += len;
        } else if (type == 1) {
            uint8_t l[320]; int i;
            for (i = 0; i < 144; i++) l[i] = 8;
            for (; i < 256; i++) l[i] = 9;
            for (; i < 280; i++) l[i] = 7;
            for (; i < 288; i++) l[i] = 8;
            hbuild(&lc, l, 288);
            for (i = 0; i < 30; i++) l[i] = 5;
            hbuild(&dc, l, 30);
            if (icodes(&s, &lc, &dc) < 0) return -1;
        } else if (type == 2) {
            static const uint8_t order[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
            uint8_t l[320]; int nlen = (int)ibits(&s, 5) + 257, ndist = (int)ibits(&s, 5) + 1, ncode = (int)ibits(&s, 4) + 4;
            if (nlen > 286 || ndist > 30) return -1;
            int i; for (i = 0; i < 19; i++) l[i] = 0;
            for (i = 0; i < ncode; i++) l[order[i]] = (uint8_t)ibits(&s, 3);
            hbuild(&lc, l, 19);
            uint8_t lens[320]; int idx = 0;
            while (idx < nlen + ndist) {
                int sym = hdecode(&s, &lc); if (sym < 0 || s.err) return -1;
                if (sym < 16) lens[idx++] = (uint8_t)sym;
                else {
                    int rep, v = 0;
                    if (sym == 16) { if (!idx) return -1; v = lens[idx - 1]; rep = 3 + (int)ibits(&s, 2); }
                    else if (sym == 17) rep = 3 + (int)ibits(&s, 3);
                    else rep = 11 + (int)ibits(&s, 7);
                    if (idx + rep > nlen + ndist) return -1;
                    while (rep--) lens[idx++] = (uint8_t)v;
                }
            }
            if (lens[256] == 0) return -1;
            hbuild(&lc, lens, nlen); hbuild(&dc, lens + nlen, ndist);
            if (icodes(&s, &lc, &dc) < 0) return -1;
        } else return -1;
    } while (!last);
    *outlen = s.dpos; return 0;
}

/* ================= extract ================= */
typedef struct { char path[32]; uint32_t method, crc, csize, usize, lofs; bool dir; } xent_t;
static xent_t xent[ZMAX_ENT];
static uint8_t cdbuf[32768], tailbuf[65536 + 64], cstage[ZSTAGE], ustage[ZSTAGE];
static int zfail(int code) { extern int vfs_set_error(int); return vfs_set_error(code); }

static int cn_toolong;
static bool clean_name(const char *in, uint32_t n, char *out, bool *dir) {
    uint32_t o = 0; *dir = false; cn_toolong = 0;
    if (!n) return false;
    if (n > 120) { cn_toolong = 1; return false; }
    if (in[n - 1] == '/' || in[n - 1] == '\\') { *dir = true; n--; }
    uint32_t seg = 0;
    if (!n) return false;
    for (uint32_t i = 0; i <= n; i++) {
        char c = i < n ? in[i] : 0; if (c == '\\') c = '/';
        if (c == '/' || c == 0) {
            if (!seg) return false;                                        /* empty segment, leading slash or '//' */
            if ((seg == 1 && out[o - 1] == '.') || (seg == 2 && out[o - 2] == '.' && out[o - 1] == '.')) return false;
            if (c == '/') { if (o >= 31) { cn_toolong = 1; return false; } out[o++] = '/'; }
            seg = 0;
        } else {
            if (c == ':' ) return false;                                    /* drive letters */
            if ((unsigned char)c < 33 || (unsigned char)c > 126) c = '_';  /* spaces / non-ASCII cannot be stored: replaced */
            if (o >= 31) { cn_toolong = 1; return false; }
            out[o++] = c; seg++;
        }
    }
    out[o] = 0; return true;
}

int zip_extract(const char *zip_path, const char *dest, uint32_t *nfiles, uint32_t *ndirs) {
    uint32_t zsize = 0; bool zdir = false;
    if (nfiles) *nfiles = 0;
    if (ndirs) *ndirs = 0;
    if (vfs_stat(zip_path, &zsize, &zdir) < 0 || zdir) return zfail(FS_ERR_NOENT);
    if (vfs_stat(dest, NULL, NULL) == 0) return zfail(FS_ERR_EXIST);
    if (zsize < 22) return zfail(FS_ERR_BADARCHIVE);
    uint32_t tl = zsize < sizeof tailbuf ? zsize : (uint32_t)sizeof tailbuf, tofs = zsize - tl;
    if (vfs_read_at(zip_path, tofs, tailbuf, tl) != (int)tl) return -1;
    int e = -1; for (int i = (int)tl - 22; i >= 0; i--) if (g32(tailbuf + i) == 0x06054B50u) { e = i; break; }
    if (e < 0) return zfail(FS_ERR_BADARCHIVE);
    const uint8_t *eo = tailbuf + e;
    uint32_t cnt = g16(eo + 10), cdsize = g32(eo + 12), cdofs = g32(eo + 16);
    if (g16(eo + 4) || g16(eo + 6) || cnt == 0xFFFF || cdsize == 0xFFFFFFFFu || cdofs == 0xFFFFFFFFu) return zfail(FS_ERR_UNSUPP);   /* multi-disk or ZIP64 */
    if (cnt > ZMAX_ENT || cdsize > sizeof cdbuf) return zfail(FS_ERR_TOOBIG);
    if ((uint64_t)cdofs + cdsize > zsize) return zfail(FS_ERR_BADARCHIVE);
    if (vfs_read_at(zip_path, cdofs, cdbuf, cdsize) != (int)cdsize) return -1;
    uint32_t p = 0, total_sectors = 0, nf = 0, nd = 1;
    size_t dl = strlen(dest);
    for (uint32_t i = 0; i < cnt; i++) {
        if (p + 46 > cdsize || g32(cdbuf + p) != 0x02014B50u) return zfail(FS_ERR_BADARCHIVE);
        const uint8_t *c = cdbuf + p; xent_t *x = &xent[i];
        uint32_t flags = g16(c + 8), nl = g16(c + 28), el = g16(c + 30), cl = g16(c + 32);
        x->method = g16(c + 10); x->crc = g32(c + 16); x->csize = g32(c + 20); x->usize = g32(c + 24); x->lofs = g32(c + 42);
        if (p + 46 + nl + el + cl > cdsize) return zfail(FS_ERR_BADARCHIVE);
        if (flags & 1) return zfail(FS_ERR_UNSUPP);                             /* encrypted */
        if (x->method != 0 && x->method != 8) return zfail(FS_ERR_UNSUPP);
        if (x->csize == 0xFFFFFFFFu || x->usize == 0xFFFFFFFFu || x->lofs == 0xFFFFFFFFu) return zfail(FS_ERR_UNSUPP);
        char rel[40]; bool d;
        if (!clean_name((const char *)c + 46, nl, rel, &d)) return zfail(cn_toolong ? FS_ERR_NAMELEN : FS_ERR_NAME);
        if (dl + 1 + strlen(rel) > 31) return zfail(FS_ERR_NAMELEN);
        memcpy(x->path, dest, dl); x->path[dl] = '/'; memcpy(x->path + dl + 1, rel, strlen(rel) + 1);
        x->dir = d;
        if (d) nd++; else {
            nf++; total_sectors += (x->usize + 511) / 512 ? (x->usize + 511) / 512 : 1;
            if (x->method == 8 && (x->usize > ZSTAGE || x->csize > ZSTAGE)) return zfail(FS_ERR_TOOBIG);   /* deflated entries are inflated in a 64 KiB stage */
            if (x->method == 0 && x->csize != x->usize) return zfail(FS_ERR_BADARCHIVE);
            for (const char *s = rel; *s; s++) if (*s == '/') nd++;               /* possible implicit parent folders (upper bound) */
        }
        for (uint32_t k = 0; k < i; k++) if (!strcmp(xent[k].path, x->path)) return zfail(FS_ERR_EXIST);   /* duplicate names */
        p += 46 + nl + el + cl;
    }
    if (!strncmp(dest, "ram/", 4)) { if (total_sectors * 512u > 65536u * 8) return zfail(FS_ERR_NOSPC); }
    else {
        fs_info_t in; fs_info(&in);
        if (in.readonly) return zfail(FS_ERR_RO);
        if (in.max_entries - in.used_entries < nf + nd) return zfail(FS_ERR_TABLE_FULL);
        if (in.free_sectors < total_sectors) return zfail(FS_ERR_NOSPC);
    }
    if (vfs_mkdir(dest) < 0) return -1;
    uint32_t files = 0, dirs = 1; int rc = 0, err = 0;
    for (uint32_t i = 0; i < cnt && !rc; i++) {
        xent_t *x = &xent[i];
        for (uint32_t k = dl + 1; x->path[k]; k++) if (x->path[k] == '/') {   /* make parent folders */
            char par[32]; memcpy(par, x->path, k); par[k] = 0;
            if (vfs_stat(par, NULL, NULL) < 0) { if (vfs_mkdir(par) < 0) { rc = -1; break; } dirs++; }
        }
        if (rc) break;
        if (x->dir) { if (vfs_stat(x->path, NULL, NULL) < 0) { if (vfs_mkdir(x->path) < 0) rc = -1; else dirs++; } continue; }
        uint8_t lh[30];
        if ((uint64_t)x->lofs + 30 > zsize || vfs_read_at(zip_path, x->lofs, lh, 30) != 30 || g32(lh) != 0x04034B50u) { err = FS_ERR_BADARCHIVE; rc = -1; break; }
        uint32_t dofs = x->lofs + 30 + g16(lh + 26) + g16(lh + 28);
        if ((uint64_t)dofs + x->csize > zsize) { err = FS_ERR_BADARCHIVE; rc = -1; break; }
        uint32_t crc = 0;
        if (x->method == 8) {
            uint32_t out = 0;
            if (vfs_read_at(zip_path, dofs, cstage, x->csize) != (int)x->csize || inflate_buf(cstage, x->csize, ustage, x->usize, &out) < 0 || out != x->usize) { err = FS_ERR_BADARCHIVE; rc = -1; break; }
            crc = crc32_upd(0, ustage, out);
            if (crc != x->crc) { err = FS_ERR_BADARCHIVE; rc = -1; break; }
            if (vfs_wopen(x->path, out) < 0 || vfs_wwrite(ustage, out) < 0 || vfs_wclose(true) < 0) { rc = -1; break; }
        } else {
            /* STORE: pass 1 verifies the checksum, pass 2 writes - a bad entry never reaches the disk */
            for (uint32_t o = 0; o < x->usize; ) { uint32_t w = x->usize - o > sizeof zchunk ? (uint32_t)sizeof zchunk : x->usize - o;
                if (vfs_read_at(zip_path, dofs + o, zchunk, w) != (int)w) { rc = -1; break; } crc = crc32_upd(crc, zchunk, w); o += w; }
            if (rc) break;
            if (crc != x->crc) { err = FS_ERR_BADARCHIVE; rc = -1; break; }
            if (vfs_wopen(x->path, x->usize) < 0) { rc = -1; break; }
            for (uint32_t o = 0; o < x->usize && !rc; ) { uint32_t w = x->usize - o > sizeof zchunk ? (uint32_t)sizeof zchunk : x->usize - o;
                if (vfs_read_at(zip_path, dofs + o, zchunk, w) != (int)w || vfs_wwrite(zchunk, w) < 0) rc = -1; else o += w; }
            if (vfs_wclose(rc == 0) < 0) rc = -1;
            if (rc) break;
        }
        files++;
    }
    if (rc) { int keep = err ? err : vfs_last_error(); (void)vfs_remove_tree(dest); (void)zfail(keep); return -1; }
    if (nfiles) *nfiles = files;
    if (ndirs) *ndirs = dirs;
    return 0;
}
