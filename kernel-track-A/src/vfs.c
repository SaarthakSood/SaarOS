#include "kernel.h"
#include "system.h"

/* VFS: a small path-aware layer over the volatile RAM disk and persistent SaarFS. Open files are buffered
 * in memory and flushed on close. The 31-byte path limit and 64 KiB file ceiling are deliberate v1 limits. */
#define MAX_FD      16
#define RAM_FILES   16
#define RAM_DIRS    16
#define FILE_MAX    65536

typedef struct { char name[32]; uint8_t *data; uint32_t size; bool used; } ramfile_t;
typedef struct { char name[32]; bool used; } ramdir_t;
static ramfile_t ram[RAM_FILES];
static ramdir_t ramdirs[RAM_DIRS];

typedef struct {
    int owner; bool used; bool ram_backend; int flags; uint32_t pos, size, cap;
    uint8_t *buf; bool dirty; char name[32];
} fdent_t;
static fdent_t fds[MAX_FD];
static int fd_owner;                                           /* pid of the native app making the current call (0 = legacy single-app path) */
void vfs_set_owner(int pid) { fd_owner = pid; }
void vfs_reset_owner(int pid) { for (int i = 0; i < MAX_FD; i++) if (fds[i].used && fds[i].owner == pid) (void)vfs_close(i + 3); }
static bool fd_mine(const fdent_t *f) { return !fd_owner || f->owner == fd_owner; }
static int verr;
int vfs_last_error(void) { return verr; }
int vfs_set_error(int e) { verr = e; return -1; }
static int vfail(int code) { verr = code; return -1; }
static int dfail(void) { verr = fs_last_error(); return -1; }   /* pass a SaarFS error through */

static bool is_ram(const char *n) { return !strncmp(n, "ram/", 4); }
static bool is_ro(const char *n) { return host_ro_path(n); }          /* "ro/<disk>/..." = a disk the user mounted read-only */
static void parent_of(const char *path, char out[32]);
static bool contains_slash(const char *s) { for (; *s; s++) if (*s == '/') return true; return false; }
static bool disk_parent_ok(const char *name) {
    char parent[32]; bool is_dir = false; parent_of(name, parent);
    return !parent[0] || (fs_stat(parent, NULL, &is_dir) == 0 && is_dir);
}
static bool path_ok(const char *n) {
    size_t l = strlen(n);
    if (!l || l > 31 || n[0] == '/' || n[l - 1] == '/') return false;
    bool ro = host_ro_path(n);                   /* names on a mounted FAT disk may contain spaces (SaarFS names may not) */
    size_t seg = 0;
    for (size_t i = 0; i <= l; i++) {
        char c = n[i];
        if (c == '/' || c == 0) {
            if (!seg || (seg == 1 && n[i - 1] == '.') || (seg == 2 && n[i - 2] == '.' && n[i - 1] == '.')) return false;
            seg = 0;
        } else {
            if (((unsigned char)c < 33 && !(ro && c == ' ')) || (unsigned char)c > 126) return false;
            seg++;
        }
    }
    return true;
}
static void parent_of(const char *path, char out[32]) {
    size_t n = strlen(path), cut = n;
    while (cut && path[cut - 1] != '/') cut--;
    if (cut) cut--;
    if (cut) { memcpy(out, path, cut); out[cut] = 0; } else out[0] = 0;
}
static bool direct_child(const char *parent, const char *entry, const char **base) {
    const char *rest = entry;
    size_t n = strlen(parent);
    if (n) {
        if (strncmp(parent, entry, n) || entry[n] != '/') return false;
        rest = entry + n + 1;
    }
    if (!*rest || contains_slash(rest)) return false;
    *base = rest;
    return true;
}
static int ram_find(const char *n) {
    for (int i = 0; i < RAM_FILES; i++) if (ram[i].used && !strcmp(ram[i].name, n)) return i;
    return -1;
}
static int ram_dir_find(const char *n) {
    for (int i = 0; i < RAM_DIRS; i++) if (ramdirs[i].used && !strcmp(ramdirs[i].name, n)) return i;
    return -1;
}
static bool ram_parent_ok(const char *n) {
    char parent[32]; parent_of(n + 4, parent);
    if (!parent[0]) return true;
    char full[32];
    if (ksnprintf(full, sizeof full, "ram/%s", parent) >= (int)sizeof full) return false;
    return ram_dir_find(full) >= 0;
}
static bool ram_has_children(const char *n) {
    char prefix[33]; size_t l = strlen(n);
    if (l + 1 >= sizeof prefix) return true;
    memcpy(prefix, n, l); prefix[l] = '/'; prefix[l + 1] = 0;
    for (int i = 0; i < RAM_FILES; i++) if (ram[i].used && !strncmp(ram[i].name, prefix, l + 1)) return true;
    for (int i = 0; i < RAM_DIRS; i++) if (ramdirs[i].used && !strncmp(ramdirs[i].name, prefix, l + 1)) return true;
    return false;
}
static int be_load(const char *n, uint8_t *dst, uint32_t max) {
    if (is_ram(n)) {
        int i = ram_find(n); if (i < 0) return -1;
        uint32_t c = ram[i].size < max ? ram[i].size : max;
        if (c) memcpy(dst, ram[i].data, c);
        return (int)c;
    }
    return fs_ready() ? fs_read(n, dst, max) : -1;
}
static int be_store(const char *n, const uint8_t *src, uint32_t len) {
    if (is_ro(n)) return -1;                                       /* belt and braces: nothing is ever stored below ro/ */
    if (is_ram(n)) {
        int i = ram_find(n);
        if (i < 0) { for (i = 0; i < RAM_FILES && ram[i].used; i++) ; if (i == RAM_FILES) return -1; }
        if (ram_dir_find(n) >= 0 || !ram_parent_ok(n)) return -1;
        uint8_t *nd = kmalloc(len ? len : 1);
        if (!nd) return -1;
        if (len) memcpy(nd, src, len);
        if (ram[i].used) kfree(ram[i].data);
        ram[i].used = true; ram[i].data = nd; ram[i].size = len;
        memset(ram[i].name, 0, 32); memcpy(ram[i].name, n, strlen(n));
        return 0;
    }
    return fs_ready() ? fs_write(n, src, len) : -1;
}

void vfs_reset(void) {
    for (int i = 0; i < MAX_FD; i++) if (fds[i].used) (void)vfs_close(i + 3);
}

int vfs_stat(const char *name, uint32_t *size, bool *is_dir) {
    if (!path_ok(name)) return -1;
    if (is_ro(name)) return host_ro_stat(name, size, is_dir);
    if (is_ram(name)) {
        int d = ram_dir_find(name);
        if (d >= 0) { if (size) *size = 0; if (is_dir) *is_dir = true; return 0; }
        int f = ram_find(name);
        if (f < 0) return -1;
        if (size) *size = ram[f].size;
        if (is_dir) *is_dir = false;
        return 0;
    }
    return fs_stat(name, size, is_dir);
}

int vfs_mkdir(const char *name) {
    if (!path_ok(name) || is_ro(name)) return -1;
    if (!is_ram(name)) return fs_ready() ? fs_mkdir(name) : -1;
    if (strlen(name) <= 4 || !ram_parent_ok(name) || ram_find(name) >= 0 || ram_dir_find(name) >= 0) return -1;
    int i; for (i = 0; i < RAM_DIRS && ramdirs[i].used; i++) ;
    if (i == RAM_DIRS) return -1;
    memset(&ramdirs[i], 0, sizeof ramdirs[i]);
    memcpy(ramdirs[i].name, name, strlen(name)); ramdirs[i].used = true;
    return 0;
}

int vfs_rmdir(const char *name) {
    if (!path_ok(name) || is_ro(name)) return -1;
    if (!is_ram(name)) return fs_ready() ? fs_rmdir(name) : -1;
    int i = ram_dir_find(name);
    if (i < 0 || ram_has_children(name)) return -1;
    memset(&ramdirs[i], 0, sizeof ramdirs[i]);
    return 0;
}

int vfs_readdir_path(const char *path, int idx, vfs_dirent_t *out) {
    if (!path || !out || idx < 0) return -1;
    if (is_ro(path)) return host_ro_readdir(path, idx, out);
    if (!is_ram(path)) {
        uint32_t size = 0; bool is_dir = false;
        if (fs_readdir(path, idx, out->name, &size, &is_dir) < 0) return -1;
        out->size = size; out->flags = is_dir ? 1u : 0u;
        return 0;
    }
    if (strcmp(path, "ram/") && (ram_dir_find(path) < 0)) return -1;
    const char *parent = path + 4;
    int seen = 0;
    for (int kind = 0; kind < 2; kind++) {
        int count = kind ? RAM_FILES : RAM_DIRS;
        for (int i = 0; i < count; i++) {
            const char *entry = kind ? ram[i].name : ramdirs[i].name;
            bool used = kind ? ram[i].used : ramdirs[i].used;
            const char *base;
            if (!used || !direct_child(parent, entry + 4, &base)) continue;
            if (seen++ != idx) continue;
            memset(out, 0, sizeof *out); memcpy(out->name, base, strlen(base));
            out->size = kind ? ram[i].size : 0; out->flags = kind ? 0u : 1u;
            return 0;
        }
    }
    return -1;
}

int vfs_open(const char *name, int flags) {
    size_t l = strlen(name);
    if (!path_ok(name)) return -1;
    if (is_ro(name)) {                                              /* read-only disk: reading only, never create/write/truncate */
        if ((flags & 3) != VFS_O_RDONLY || (flags & (VFS_O_CREAT | VFS_O_TRUNC | VFS_O_APPEND))) return vfail(FS_ERR_RO);
        uint32_t sz = 0; bool dd = false;
        if (host_ro_stat(name, &sz, &dd) < 0 || dd) return vfail(FS_ERR_NOENT);
        if (sz > FILE_MAX) return vfail(FS_ERR_TOOBIG);
        int rfd = -1; for (int i = 0; i < MAX_FD; i++) if (!fds[i].used) { rfd = i; break; }
        if (rfd < 0) return -1;
        fdent_t *rf = &fds[rfd]; memset(rf, 0, sizeof(*rf)); rf->owner = fd_owner; rf->buf = kmalloc(FILE_MAX);
        if (!rf->buf) return -1;
        int rn = host_ro_read(name, 0, rf->buf, FILE_MAX);
        if (rn < 0) { kfree(rf->buf); return vfail(FS_ERR_IO); }
        rf->used = true; rf->flags = VFS_O_RDONLY; rf->size = (uint32_t)rn; rf->cap = FILE_MAX; rf->dirty = false; memcpy(rf->name, name, l);
        return rfd + 3;
    }
    bool is_dir = false;
    bool exists = vfs_stat(name, NULL, &is_dir) == 0;
    if (exists && is_dir) return -1;
    if (is_ram(name) ? !ram_parent_ok(name) : !disk_parent_ok(name)) return -1;
    if (!exists && !(flags & VFS_O_CREAT)) return -1;
    int fd = -1;
    for (int i = 0; i < MAX_FD; i++) if (!fds[i].used) { fd = i; break; }
    if (fd < 0) return -1;
    fdent_t *f = &fds[fd]; memset(f, 0, sizeof(*f)); f->owner = fd_owner;
    f->buf = kmalloc(FILE_MAX);
    if (!f->buf) return -1;
    int n = 0;
    if (exists && !(flags & VFS_O_TRUNC)) {
        uint32_t have = 0;
        if (vfs_stat(name, &have, NULL) == 0 && have > FILE_MAX) { kfree(f->buf); return vfail(FS_ERR_TOOBIG); }   /* never hand out (and later re-save) a silently truncated file */
        n = be_load(name, f->buf, FILE_MAX);
        if (n < 0) { kfree(f->buf); return -1; }
    } else {
        n = 0;
        f->dirty = true;
    }
    f->used = true; f->ram_backend = is_ram(name); f->flags = flags; f->size = (uint32_t)n; f->cap = FILE_MAX;
    f->pos = (flags & VFS_O_APPEND) ? f->size : 0;
    memcpy(f->name, name, l);
    return fd + 3;
}

int vfs_close(int fd) {
    if (fd < 3 || fd >= MAX_FD + 3) return (fd >= 0 && fd < 3) ? 0 : -1;
    fdent_t *f = &fds[fd - 3]; if (!f->used || !fd_mine(f)) return -1;
    int rc = f->dirty ? be_store(f->name, f->buf, f->size) : 0;
    kfree(f->buf); memset(f, 0, sizeof(*f));
    return rc;
}

int vfs_read(int fd, void *buf, uint32_t n) {
    if (fd == 0) {
        uint32_t i = 0; while (i < n && keyboard_haschar()) ((char *)buf)[i++] = keyboard_getchar();
        return (int)i;
    }
    if (fd < 3 || fd >= MAX_FD + 3 || !fds[fd - 3].used || !fd_mine(&fds[fd - 3]) || (n && !buf)) return -1;
    fdent_t *f = &fds[fd - 3];
    if ((f->flags & 3) == VFS_O_WRONLY) return -1;
    if (f->pos >= f->size) return 0;
    uint32_t c = f->size - f->pos < n ? f->size - f->pos : n;
    memcpy(buf, f->buf + f->pos, c); f->pos += c;
    return (int)c;
}

int vfs_write(int fd, const void *buf, uint32_t n) {
    if (fd == 1 || fd == 2) { for (uint32_t i = 0; i < n; i++) kputc(((const char *)buf)[i]); return (int)n; }
    if (fd < 3 || fd >= MAX_FD + 3 || !fds[fd - 3].used || !fd_mine(&fds[fd - 3]) || (n && !buf)) return -1;
    fdent_t *f = &fds[fd - 3];
    if ((f->flags & 3) == VFS_O_RDONLY) return -1;
    if (f->flags & VFS_O_APPEND) f->pos = f->size;
    if (f->pos + n < f->pos || f->pos + n > f->cap) return -1;
    if (f->pos > f->size) memset(f->buf + f->size, 0, f->pos - f->size);
    if (n) memcpy(f->buf + f->pos, buf, n);
    f->pos += n; if (f->pos > f->size) f->size = f->pos;
    f->dirty = true;
    return (int)n;
}

int vfs_lseek(int fd, int off, int whence) {
    if (fd < 3 || fd >= MAX_FD + 3 || !fds[fd - 3].used || !fd_mine(&fds[fd - 3])) return -1;
    fdent_t *f = &fds[fd - 3];
    int64_t base = whence == VFS_SEEK_SET ? 0 : whence == VFS_SEEK_CUR ? (int64_t)f->pos : whence == VFS_SEEK_END ? (int64_t)f->size : -1;
    if (base < 0) return -1;
    int64_t p = base + off; if (p < 0 || p > (int64_t)f->cap) return -1;
    f->pos = (uint32_t)p; return (int)p;
}

int vfs_readdir(int idx, char *name32, uint32_t *size) {
    int seen = 0;
    for (int i = 0; i < RAM_FILES; i++) if (ram[i].used) {
        if (seen++ == idx) { memcpy(name32, ram[i].name, 32); if (size) *size = ram[i].size; return 0; }
    }
    return fs_ready() ? fs_list(idx - seen, name32, size) : -1;
}
int vfs_finddir(const char *name, uint32_t *size) {
    bool is_dir = false;
    if (vfs_stat(name, size, &is_dir) < 0 || is_dir) return -1;
    return 0;
}
bool name_is_internal(const char *n) { return !strncmp(n, ".trash.", 7); }
int vfs_rename(const char *from, const char *to) {
    if (is_ro(from) || is_ro(to)) return vfail(FS_ERR_RO);
    if (is_ram(from) != is_ram(to) || !path_ok(from) || !path_ok(to)) return -1;
    if (is_ram(from)) {
        int i = ram_find(from), d = ram_dir_find(from);
        if (i >= 0) {
            if (ram_find(to) >= 0 || ram_dir_find(to) >= 0 || !ram_parent_ok(to)) return -2;
            memset(ram[i].name, 0, 32); memcpy(ram[i].name, to, strlen(to)); return 0;
        }
        size_t n = strlen(from);
        bool into_self = !strncmp(from, to, n) && to[n] == '/';
        if (d >= 0 && !into_self && ram_parent_ok(to) && ram_find(to) < 0 && ram_dir_find(to) < 0) {
            size_t tl = strlen(to);
            if (ram_has_children(from)) {                                /* folder with items: rename it and everything below in one in-memory step */
                for (int k = 0; k < RAM_FILES; k++) if (ram[k].used && !strncmp(ram[k].name, from, n) && ram[k].name[n] == '/' && tl + strlen(ram[k].name) - n > 31) return vfail(FS_ERR_NAMELEN);
                for (int k = 0; k < RAM_DIRS; k++) if (ramdirs[k].used && !strncmp(ramdirs[k].name, from, n) && ramdirs[k].name[n] == '/' && tl + strlen(ramdirs[k].name) - n > 31) return vfail(FS_ERR_NAMELEN);
                for (int k = 0; k < RAM_FILES; k++) if (ram[k].used && !strncmp(ram[k].name, from, n) && ram[k].name[n] == '/') {
                    char t[32]; memcpy(t, to, tl); memcpy(t + tl, ram[k].name + n, strlen(ram[k].name + n) + 1); memset(ram[k].name, 0, 32); memcpy(ram[k].name, t, strlen(t)); }
                for (int k = 0; k < RAM_DIRS; k++) if (ramdirs[k].used && !strncmp(ramdirs[k].name, from, n) && ramdirs[k].name[n] == '/') {
                    char t[32]; memcpy(t, to, tl); memcpy(t + tl, ramdirs[k].name + n, strlen(ramdirs[k].name + n) + 1); memset(ramdirs[k].name, 0, 32); memcpy(ramdirs[k].name, t, strlen(t)); }
            }
            memset(ramdirs[d].name, 0, 32); memcpy(ramdirs[d].name, to, tl); return 0;
        }
        return vfail(FS_ERR_INVAL);
    }
    if (!fs_ready()) return vfail(FS_ERR_NOFS);
    int rc = fs_rename(from, to); if (rc < 0) verr = fs_last_error(); return rc;
}
int vfs_remove(const char *name) {
    if (is_ro(name)) return vfail(FS_ERR_RO);
    if (is_ram(name)) {
        int i = ram_find(name);
        if (i >= 0) { kfree(ram[i].data); memset(&ram[i], 0, sizeof ram[i]); return 0; }
        return vfs_rmdir(name);
    }
    return fs_ready() ? fs_delete(name) : -1;
}
void vfs_ram_usage(uint32_t *files, uint32_t *bytes) {
    uint32_t f = 0, b = 0;
    for (int i = 0; i < RAM_FILES; i++) if (ram[i].used) { f++; b += ram[i].size; }
    *files = f; *bytes = b;
}

/* ======== v8.12: streaming I/O, whole-folder copy / move / delete, error codes ======== */
int vfs_read_at(const char *name, uint32_t off, void *buf, uint32_t n) {
    if (!path_ok(name)) return vfail(FS_ERR_NAME);
    if (is_ro(name)) { int r = host_ro_read(name, off, buf, n); return r < 0 ? vfail(FS_ERR_NOENT) : r; }
    if (is_ram(name)) {
        int i = ram_find(name); if (i < 0) return vfail(FS_ERR_NOENT);
        if (off >= ram[i].size) return 0;
        if (n > ram[i].size - off) n = ram[i].size - off;
        if (n) memcpy(buf, ram[i].data + off, n);
        return (int)n;
    }
    int r = fs_read_at(name, off, buf, n); if (r < 0) dfail(); return r;
}

static struct { bool open, ram; char name[32]; uint8_t *buf; uint32_t total, written; } vw;
int vfs_wopen(const char *name, uint32_t total) {
    if (!path_ok(name)) return vfail(FS_ERR_NAME);
    if (is_ro(name)) return vfail(FS_ERR_RO);
    if (vw.open) return vfail(FS_ERR_INVAL);
    bool d = false;
    if (vfs_stat(name, NULL, &d) == 0 && d) return vfail(FS_ERR_ISDIR);
    if (is_ram(name)) {
        if (total > FILE_MAX) return vfail(FS_ERR_TOOBIG);
        if (!ram_parent_ok(name)) return vfail(FS_ERR_NOTDIR);
        int i = ram_find(name); if (i < 0) { for (i = 0; i < RAM_FILES && ram[i].used; i++) ; if (i == RAM_FILES) return vfail(FS_ERR_TABLE_FULL); }
        vw.buf = kmalloc(total ? total : 1); if (!vw.buf) return vfail(FS_ERR_NOSPC);
        vw.ram = true;
    } else {
        if (!fs_ready()) return vfail(FS_ERR_NOFS);
        if (fs_wopen(name, total) < 0) return dfail();
        vw.ram = false; vw.buf = NULL;
    }
    vw.open = true; vw.total = total; vw.written = 0; memset(vw.name, 0, 32); memcpy(vw.name, name, strlen(name));
    return 0;
}
int vfs_wwrite(const void *data, uint32_t n) {
    if (!vw.open || (n && !data) || n > vw.total - vw.written) return vfail(FS_ERR_INVAL);
    if (vw.ram) memcpy(vw.buf + vw.written, data, n);
    else if (fs_wwrite(data, n) < 0) return dfail();
    vw.written += n; return 0;
}
int vfs_wclose(bool commit) {
    if (!vw.open) return vfail(FS_ERR_INVAL);
    vw.open = false; int rc = 0;
    if (vw.ram) {
        if (commit && vw.written == vw.total) { if (be_store(vw.name, vw.buf, vw.total) < 0) rc = vfail(FS_ERR_NOSPC); }
        else if (commit) rc = vfail(FS_ERR_INVAL);
        kfree(vw.buf); vw.buf = NULL;
    } else if (fs_wclose(commit) < 0) rc = dfail();
    return rc;
}

static bool join_path(char out[32], const char *dir, const char *name) {
    size_t a = strlen(dir), b = strlen(name), slash = (a && dir[a - 1] != '/') ? 1 : 0;
    if (a + slash + b > 31) return false;
    memcpy(out, dir, a); if (slash) out[a] = '/'; memcpy(out + a + slash, name, b + 1);
    return true;
}
static uint32_t sectors_for(uint32_t bytes) { uint32_t s = (bytes + 511) / 512; return s ? s : 1; }

/* count what is below `path`; `dst` (may be NULL) = where it would be copied: max_len is the longest resulting path */
static int tree_walk(const char *path, int depth, const char *src_root, const char *dst_root, vfs_tree_t *t) {
    uint32_t size = 0; bool dir = false;
    if (depth > 12) return vfail(FS_ERR_NAMELEN);
    if (vfs_stat(path, &size, &dir) < 0) return vfail(FS_ERR_NOENT);
    if (dst_root) { size_t l = strlen(dst_root) + strlen(path) - strlen(src_root); if (l > t->max_len) t->max_len = (uint32_t)l; }
    if (!dir) { t->files++; t->bytes += size; t->sectors += sectors_for(size); return 0; }
    t->dirs++;
    vfs_dirent_t de;
    for (int i = 0; vfs_readdir_path(path, i, &de) == 0; i++) {
        char child[32]; if (!join_path(child, path, de.name)) return vfail(FS_ERR_NAMELEN);
        if (tree_walk(child, depth + 1, src_root, dst_root, t) < 0) return -1;
    }
    return 0;
}
int vfs_tree_stat(const char *path, vfs_tree_t *t) {
    memset(t, 0, sizeof *t);
    if (!path_ok(path)) return vfail(FS_ERR_NAME);
    return tree_walk(path, 0, path, NULL, t);
}

int vfs_copy_file(const char *from, const char *to, bool overwrite) {
    if (!path_ok(from) || !path_ok(to)) return vfail(FS_ERR_NAME);
    uint32_t size = 0; bool dir = false, tdir = false;
    if (vfs_stat(from, &size, &dir) < 0) return vfail(FS_ERR_NOENT);
    if (dir) return vfail(FS_ERR_ISDIR);
    if (!strcmp(from, to)) return vfail(FS_ERR_INVAL);
    bool exists = vfs_stat(to, NULL, &tdir) == 0;
    if (exists && tdir) return vfail(FS_ERR_ISDIR);
    if (exists && !overwrite) return vfail(FS_ERR_EXIST);
    if (!is_ram(from) && !is_ram(to)) { if (fs_copy(from, to, overwrite) < 0) return dfail(); return 0; }
    if (size > FILE_MAX) return vfail(FS_ERR_TOOBIG);          /* RAM files are capped; disk-to-disk copies have no cap */
    if (vfs_wopen(to, size) < 0) return -1;
    uint8_t *buf = kmalloc(1024); if (!buf) { vfs_wclose(false); return vfail(FS_ERR_NOSPC); }
    uint32_t off = 0; int rc = 0;
    while (off < size) {
        int n = vfs_read_at(from, off, buf, size - off > 1024 ? 1024 : size - off);
        if (n <= 0 || vfs_wwrite(buf, (uint32_t)n) < 0) { rc = -1; break; }
        off += (uint32_t)n;
    }
    kfree(buf);
    int e = verr;
    if (vfs_wclose(rc == 0) < 0 && rc == 0) rc = -1; else if (rc) verr = e;
    return rc;
}

static int remove_tree_rec(const char *path, int depth) {
    uint32_t size; bool dir = false;
    if (depth > 12 || vfs_stat(path, &size, &dir) < 0) return vfail(FS_ERR_NOENT);
    if (dir) {
        vfs_dirent_t de;
        while (vfs_readdir_path(path, 0, &de) == 0) {
            char child[32]; if (!join_path(child, path, de.name)) return vfail(FS_ERR_NAMELEN);
            if (remove_tree_rec(child, depth + 1) < 0) return -1;
        }
        int rc = vfs_rmdir(path); if (rc < 0 && !verr) verr = FS_ERR_IO; return rc;
    }
    return vfs_remove(path) < 0 ? (verr = is_ram(path) ? FS_ERR_IO : fs_last_error(), -1) : 0;
}
int vfs_remove_tree(const char *path) {
    if (is_ro(path)) return vfail(FS_ERR_RO);
    if (!path_ok(path) || !strcmp(path, "ram/")) return vfail(FS_ERR_NAME);
    return remove_tree_rec(path, 0);
}

static int copy_tree_rec(const char *from, const char *to, int depth) {
    uint32_t size; bool dir = false;
    if (depth > 12 || vfs_stat(from, &size, &dir) < 0) return vfail(FS_ERR_NOENT);
    if (!dir) return vfs_copy_file(from, to, false);
    if (vfs_mkdir(to) < 0) { if (!verr) verr = is_ram(to) ? FS_ERR_TABLE_FULL : fs_last_error(); return -1; }
    vfs_dirent_t de;
    for (int i = 0; vfs_readdir_path(from, i, &de) == 0; i++) {
        char cf[32], ct[32];
        if (!join_path(cf, from, de.name) || !join_path(ct, to, de.name)) return vfail(FS_ERR_NAMELEN);
        if (copy_tree_rec(cf, ct, depth + 1) < 0) return -1;
    }
    return 0;
}
static bool under_path(const char *root, const char *p) { size_t n = strlen(root); return !strncmp(root, p, n) && p[n] == '/'; }
/* copy a file or a whole folder tree. The destination must not exist (use vfs_copy_file for a file replace).
 * Everything is checked first (names, entry count, space); if it still fails midway, the half-made copy is removed. */
int vfs_copy(const char *from, const char *to) {
    if (!path_ok(from) || !path_ok(to)) return vfail(FS_ERR_NAME);
    bool dir = false;
    if (vfs_stat(from, NULL, &dir) < 0) return vfail(FS_ERR_NOENT);
    if (!strcmp(from, to) || under_path(from, to)) return vfail(FS_ERR_INVAL);
    if (vfs_stat(to, NULL, NULL) == 0) return vfail(FS_ERR_EXIST);
    if (!dir) return vfs_copy_file(from, to, false);
    vfs_tree_t t; memset(&t, 0, sizeof t);
    if (tree_walk(from, 0, from, to, &t) < 0) return -1;
    if (t.max_len > 31) return vfail(FS_ERR_NAMELEN);
    if (!is_ram(to)) {
        if (!fs_ready()) return vfail(FS_ERR_NOFS);
        fs_info_t in; fs_info(&in);
        if (in.readonly) return vfail(FS_ERR_RO);
        if (in.max_entries - in.used_entries < t.files + t.dirs) return vfail(FS_ERR_TABLE_FULL);
        if (in.free_sectors < t.sectors) return vfail(FS_ERR_NOSPC);
    } else {
        uint32_t rf = 0, rd = 0;
        for (int i = 0; i < RAM_FILES; i++) if (!ram[i].used) rf++;
        for (int i = 0; i < RAM_DIRS; i++) if (!ramdirs[i].used) rd++;
        if (rf < t.files || rd < t.dirs) return vfail(FS_ERR_TABLE_FULL);
        if (t.bytes > FILE_MAX * 16u || heap_free_bytes() < t.bytes + 262144u) return vfail(FS_ERR_NOSPC);
    }
    if (copy_tree_rec(from, to, 0) < 0) { int e = verr; (void)vfs_remove_tree(to); verr = e; return -1; }
    return 0;
}

/* move = rename inside one backend (atomic per step, see fs_rename); across backends copy first, delete the original last */
int vfs_move(const char *from, const char *to) {
    if (!path_ok(from) || !path_ok(to)) return vfail(FS_ERR_NAME);
    if (vfs_stat(from, NULL, NULL) < 0) return vfail(FS_ERR_NOENT);
    if (!strcmp(from, to)) return vfail(FS_ERR_INVAL);
    if (vfs_stat(to, NULL, NULL) == 0) return vfail(FS_ERR_EXIST);
    if (is_ram(from) == is_ram(to)) { int rc = vfs_rename(from, to); if (rc == -2) verr = FS_ERR_EXIST; else if (rc < 0 && !is_ram(from)) verr = fs_last_error(); return rc < 0 ? -1 : 0; }
    if (vfs_copy(from, to) < 0) return -1;
    if (vfs_remove_tree(from) < 0) return vfail(FS_ERR_PARTIAL);
    return 0;
}
