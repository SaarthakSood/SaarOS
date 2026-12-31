#include "kernel.h"
#include "system.h"

/* SaarFS v1 (on-disk format UNCHANGED since v8.11): sector 0 = superblock, sectors 1-8 = 64 x 64-byte entries,
 * data from sector 9. Directories are metadata-only entries; files are single contiguous extents.
 * Paths are stored in the 31-byte name field, so nested paths need no layout change.
 *
 * v8.12 reliability rules:
 *  - every metadata change touches exactly ONE table entry and is committed with ONE 512-byte sector write
 *    (a power cut can therefore never leave a half-written table);
 *  - file data is written to a NEW extent first and the entry is switched afterwards (copy-on-write), so an
 *    interrupted write leaves the old file intact; in-place rewrite is only a last resort when the disk has no
 *    room for a second extent (counted in fs_stat_inplace);
 *  - free space is derived from the table (first-fit over the gaps), so deleted files really give space back;
 *  - mount validates the whole table; a damaged volume mounts READ-ONLY and is never offered for formatting. */
#define TABLE_LBA     1
#define TABLE_SECTORS 8
#define MAX_FILES     64
#define DATA_START    (TABLE_LBA + TABLE_SECTORS)
#define FS_DIR_MAGIC  0x44524952u /* "DIRR"; zero means a legacy regular file */

typedef struct { char magic[8]; uint32_t total, table_lba, table_sectors, data_start; } __attribute__((packed)) super_t;
typedef struct { char name[32]; uint32_t start, size, cap, used, pad[4]; } __attribute__((packed)) entry_t;
static entry_t table[MAX_FILES];
static bool ready, readonly_;
static int  state_ = FS_STATE_NONE, last_err;
static uint32_t inplace_writes;

bool fs_ready(void) { return ready; }
int  fs_state(void) { return state_; }
bool fs_readonly(void) { return ready && readonly_; }
int  fs_last_error(void) { return last_err; }
uint32_t fs_stat_inplace(void) { return inplace_writes; }
static int fail(int code) { last_err = code; return -1; }
const char *fs_strerror(int e) {
    switch (e) {
    case FS_ERR_NONE: return "no error";
    case FS_ERR_NOFS: return "no usable filesystem on the disk";
    case FS_ERR_RO: return "the disk is read-only (damaged filesystem)";
    case FS_ERR_NAME: return "invalid name";
    case FS_ERR_NAMELEN: return "name or path too long (31 characters max)";
    case FS_ERR_NOENT: return "not found";
    case FS_ERR_EXIST: return "an item with that name already exists";
    case FS_ERR_NOTDIR: return "parent folder does not exist";
    case FS_ERR_ISDIR: return "that is a folder";
    case FS_ERR_NOTEMPTY: return "folder is not empty";
    case FS_ERR_TABLE_FULL: return "too many items on the disk (64 max)";
    case FS_ERR_NOSPC: return "not enough free space on the disk";
    case FS_ERR_IO: return "disk read/write error";
    case FS_ERR_INVAL: return "invalid request";
    case FS_ERR_TOOBIG: return "file too large for this operation";
    case FS_ERR_PARTIAL: return "copied, but the original could not be fully removed";
    case FS_ERR_UNSUPP: return "unsupported feature";
    case FS_ERR_BADARCHIVE: return "damaged or invalid archive";
    }
    return "unknown error";
}

static bool save_entry(int i) { return ata_write(TABLE_LBA + (uint32_t)(i / 8), 1, &table[(i / 8) * 8]); }

static bool contains_slash(const char *s) { for (; *s; s++) if (*s == '/') return true; return false; }
static bool is_dir_entry(const entry_t *e) { return e->pad[0] == FS_DIR_MAGIC; }
static bool name_syntax(const char *n, size_t l) {
    if (l == 0 || n[0] == '/' || n[l - 1] == '/') return false;
    size_t seg = 0;
    for (size_t i = 0; i <= l; i++) {
        char c = n[i];
        if (c == '/' || c == 0) {
            if (seg == 0) return false;
            if ((seg == 1 && n[i - 1] == '.') || (seg == 2 && n[i - 2] == '.' && n[i - 1] == '.')) return false;
            seg = 0;
        } else {
            if ((unsigned char)c < 33 || (unsigned char)c > 126) return false;
            seg++;
        }
    }
    return true;
}
static bool name_ok(const char *n) { size_t l = strlen(n); return l <= 31 && name_syntax(n, l); }
/* sets the specific error: too long vs. malformed */
static bool name_check(const char *n) {
    size_t l = strlen(n);
    if (l > 31) { last_err = FS_ERR_NAMELEN; return false; }
    if (!name_syntax(n, l)) { last_err = FS_ERR_NAME; return false; }
    return true;
}
static int find(const char *n) {
    for (int i = 0; i < MAX_FILES; i++) if (table[i].used && !strcmp(table[i].name, n)) return i;
    return -1;
}
static int free_slot(void) {
    for (int i = 0; i < MAX_FILES; i++) if (!table[i].used) return i;
    return -1;
}
static void parent_of(const char *path, char out[32]) {
    size_t n = strlen(path), cut = n;
    while (cut && path[cut - 1] != '/') cut--;
    if (cut) cut--;
    if (cut) { memcpy(out, path, cut); out[cut] = 0; }
    else out[0] = 0;
}
static bool parent_ok(const char *path) {
    char parent[32]; parent_of(path, parent);
    if (!parent[0]) return true;
    int p = find(parent);
    return p >= 0 && is_dir_entry(&table[p]);
}
static bool has_children(const char *path) {
    char prefix[33]; size_t n = strlen(path);
    if (n + 1 >= sizeof prefix) return true;
    memcpy(prefix, path, n); prefix[n] = '/'; prefix[n + 1] = 0;
    for (int i = 0; i < MAX_FILES; i++)
        if (table[i].used && !strncmp(table[i].name, prefix, n + 1)) return true;
    return false;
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
static bool extent_ok(const entry_t *e) {
    uint64_t end = (uint64_t)e->start + e->cap;
    return e->start >= DATA_START && end <= ata_sectors() && (uint64_t)e->size <= (uint64_t)e->cap * 512u;
}

/* ---- space accounting: extents sorted by start, first-fit over the gaps ---- */
static int sorted_extents(int *idx) {
    int n = 0;
    for (int i = 0; i < MAX_FILES; i++)
        if (table[i].used && !is_dir_entry(&table[i]) && table[i].cap) {
            int k = n++;
            while (k > 0 && table[idx[k - 1]].start > table[i].start) { idx[k] = idx[k - 1]; k--; }
            idx[k] = i;
        }
    return n;
}
/* returns the start LBA of the first gap with >= need sectors, or 0 */
static uint32_t alloc_extent(uint32_t need) {
    int idx[MAX_FILES]; int n = sorted_extents(idx);
    uint32_t cur = DATA_START, total = ata_sectors();
    for (int k = 0; k < n; k++) {
        const entry_t *e = &table[idx[k]];
        if (e->start >= cur && e->start - cur >= need) return cur;
        if (e->start + e->cap > cur) cur = e->start + e->cap;
    }
    return (total > cur && total - cur >= need) ? cur : 0;
}
uint32_t fs_free_sectors(void) {
    if (!ready) return 0;
    int idx[MAX_FILES]; int n = sorted_extents(idx);
    uint32_t cur = DATA_START, total = ata_sectors(), freeS = 0;
    for (int k = 0; k < n; k++) {
        const entry_t *e = &table[idx[k]];
        if (e->start > cur) freeS += e->start - cur;
        if (e->start + e->cap > cur) cur = e->start + e->cap;
    }
    if (total > cur) freeS += total - cur;
    return freeS;
}
uint32_t fs_largest_free(void) {
    if (!ready) return 0;
    int idx[MAX_FILES]; int n = sorted_extents(idx);
    uint32_t cur = DATA_START, total = ata_sectors(), best = 0;
    for (int k = 0; k < n; k++) {
        const entry_t *e = &table[idx[k]];
        if (e->start > cur && e->start - cur > best) best = e->start - cur;
        if (e->start + e->cap > cur) cur = e->start + e->cap;
    }
    if (total > cur && total - cur > best) best = total - cur;
    return best;
}
void fs_info(fs_info_t *o) {
    memset(o, 0, sizeof *o);
    o->state = state_; o->readonly = readonly_; o->total_sectors = ata_sectors();
    o->max_entries = MAX_FILES;
    if (!ready) return;
    for (int i = 0; i < MAX_FILES; i++) {
        if (!table[i].used) continue;
        o->used_entries++;
        if (is_dir_entry(&table[i])) o->dirs++; else { o->files++; o->data_bytes += table[i].size; o->reserved_sectors += table[i].cap; }
    }
    o->free_sectors = fs_free_sectors(); o->largest_free = fs_largest_free(); o->inplace_writes = inplace_writes;
}

/* ---- integrity check (read-only; never changes the disk) ---- */
int fs_check(fs_check_t *r) {
    fs_check_t local; if (!r) r = &local;
    memset(r, 0, sizeof *r);
    if (state_ == FS_STATE_NONE || state_ == FS_STATE_UNFORMATTED || state_ == FS_STATE_UNSUPPORTED) { r->errors = 1; r->bad_super = 1; return -1; }
    int idx[MAX_FILES];
    for (int i = 0; i < MAX_FILES; i++) {
        const entry_t *e = &table[i];
        if (!e->used) { continue; }
        r->entries++;
        bool term = false;
        for (unsigned j = 0; j < sizeof e->name; j++) if (!e->name[j]) { term = true; break; }
        if (e->used != 1 || !term || !name_ok(e->name)) { r->bad_name++; continue; }
        for (int k = 0; k < i; k++) if (table[k].used && !strcmp(table[k].name, e->name)) { r->duplicates++; break; }
        char parent[32]; parent_of(e->name, parent);
        if (parent[0]) { int p = find(parent); if (p < 0 || !is_dir_entry(&table[p])) r->orphans++; }
        if (is_dir_entry(e)) {
            r->dirs++;
            if (e->start || e->size || e->cap) r->bad_extent++;
        } else {
            r->files++;
            if (e->pad[0] != 0 || !extent_ok(e)) r->bad_extent++;
        }
    }
    int n = 0;
    for (int i = 0; i < MAX_FILES; i++)
        if (table[i].used && !is_dir_entry(&table[i]) && table[i].pad[0] == 0 && table[i].cap && extent_ok(&table[i])) {
            int k = n++;
            while (k > 0 && table[idx[k - 1]].start > table[i].start) { idx[k] = idx[k - 1]; k--; }
            idx[k] = i;
        }
    for (int k = 1; k < n; k++) {
        const entry_t *a = &table[idx[k - 1]], *b = &table[idx[k]];
        if (a->start + a->cap > b->start) r->overlaps++;
    }
    r->errors = r->bad_name + r->duplicates + r->orphans + r->bad_extent + r->overlaps;
    return r->errors ? -1 : 0;
}

bool fs_mount(void) {
    ready = false; readonly_ = false; state_ = FS_STATE_NONE; last_err = 0;
    if (!ata_sectors()) return false;
    uint8_t sec[512];
    if (!ata_read(0, 1, sec)) { state_ = FS_STATE_NONE; return false; }
    if (memcmp(sec, "SAARFS01", 8) != 0) { state_ = FS_STATE_UNFORMATTED; return false; }
    const super_t *sb = (const super_t *)sec;
    if (sb->table_lba != TABLE_LBA || sb->table_sectors != TABLE_SECTORS || sb->data_start != DATA_START) { state_ = FS_STATE_UNSUPPORTED; return false; }
    if (!ata_read(TABLE_LBA, TABLE_SECTORS, table)) { state_ = FS_STATE_UNSUPPORTED; return false; }
    for (int i = 0; i < MAX_FILES; i++) table[i].name[31] = 0;      /* in memory only: keeps string ops in bounds on a damaged table */
    state_ = FS_STATE_OK; ready = true;
    if (fs_check(NULL) != 0) { state_ = FS_STATE_DAMAGED; readonly_ = true; }
    return true;
}

bool fs_format(void) {
    last_err = 0;
    if (!ata_sectors() || ata_sectors() < DATA_START + 8) return false;
    uint8_t sec[512];
    memset(sec, 0, sizeof(sec));
    super_t *sb = (super_t *)sec;
    memcpy(sb->magic, "SAARFS01", 8);
    sb->total = ata_sectors(); sb->table_lba = TABLE_LBA; sb->table_sectors = TABLE_SECTORS; sb->data_start = DATA_START;
    memset(table, 0, sizeof(table));
    if (!ata_write(TABLE_LBA, TABLE_SECTORS, table) || !ata_write(0, 1, sec)) return false;
    ready = true; readonly_ = false; state_ = FS_STATE_OK;
    return true;
}

static int gate(void) { if (!ready) return fail(FS_ERR_NOFS); if (readonly_) return fail(FS_ERR_RO); return 0; }

int fs_stat(const char *name, uint32_t *size, bool *is_dir) {
    if (!ready) return fail(FS_ERR_NOFS);
    if (!name_check(name)) return -1;
    int i = find(name);
    if (i < 0) return fail(FS_ERR_NOENT);
    if (size) *size = table[i].size;
    if (is_dir) *is_dir = is_dir_entry(&table[i]);
    return 0;
}

int fs_mkdir(const char *name) {
    if (gate()) return -1;
    if (!name_check(name)) return -1;
    if (find(name) >= 0) return fail(FS_ERR_EXIST);
    if (!parent_ok(name)) return fail(FS_ERR_NOTDIR);
    int i = free_slot();
    if (i < 0) return fail(FS_ERR_TABLE_FULL);
    memset(&table[i], 0, sizeof table[i]);
    memcpy(table[i].name, name, strlen(name));
    table[i].used = 1; table[i].pad[0] = FS_DIR_MAGIC;
    if (save_entry(i)) return 0;
    memset(&table[i], 0, sizeof table[i]);
    return fail(FS_ERR_IO);
}

int fs_rmdir(const char *name) {
    if (gate()) return -1;
    if (!name_check(name)) return -1;
    int i = find(name);
    if (i < 0) return fail(FS_ERR_NOENT);
    if (!is_dir_entry(&table[i])) return fail(FS_ERR_NOTDIR);
    if (has_children(name)) return fail(FS_ERR_NOTEMPTY);
    entry_t old = table[i]; memset(&table[i], 0, sizeof table[i]);
    if (save_entry(i)) return 0;
    table[i] = old;
    return fail(FS_ERR_IO);
}

/* switch entry i to a freshly written extent. The caller has already written (and flushed) the data. */
static int commit_file(int i, const char *name, uint32_t start, uint32_t cap, uint32_t size) {
    entry_t old = table[i];
    memset(&table[i], 0, sizeof table[i]);
    memcpy(table[i].name, name, strlen(name));
    table[i].start = start; table[i].cap = cap; table[i].size = size; table[i].used = 1;
    if (save_entry(i)) return 0;
    table[i] = old;
    return fail(FS_ERR_IO);
}

int fs_write(const char *name, const void *data, uint32_t len) {
    if (gate()) return -1;
    if (!name_check(name)) return -1;
    if (len && !data) return fail(FS_ERR_INVAL);
    if (!parent_ok(name)) return fail(FS_ERR_NOTDIR);
    uint32_t need = (len + 511) / 512, cap = need ? need : 1;
    int i = find(name);
    if (i >= 0 && is_dir_entry(&table[i])) return fail(FS_ERR_ISDIR);
    if (i < 0) { i = free_slot(); if (i < 0) return fail(FS_ERR_TABLE_FULL); }
    bool existed = table[i].used != 0;
    uint32_t start = alloc_extent(cap);           /* copy-on-write: never the file's own extent */
    bool inplace = false;
    if (!start) {
        if (existed && table[i].cap >= need && extent_ok(&table[i])) { start = table[i].start; cap = table[i].cap; inplace = true; }
        else return fail(FS_ERR_NOSPC);
    }
    const uint8_t *p = data;
    uint8_t sec[512];
    for (uint32_t s = 0; s < need; s++) {
        uint32_t chunk = len - s * 512 > 512 ? 512 : len - s * 512;
        memset(sec, 0, 512); memcpy(sec, p + s * 512, chunk);
        if (!ata_write(start + s, 1, sec)) return fail(FS_ERR_IO);
    }
    if (inplace) inplace_writes++;
    return commit_file(i, name, start, cap, len);
}

int fs_read(const char *name, void *buf, uint32_t max) {
    if (!ready) return fail(FS_ERR_NOFS);
    int i = find(name);
    if (i < 0) return fail(FS_ERR_NOENT);
    if (is_dir_entry(&table[i])) return fail(FS_ERR_ISDIR);
    if (max && !buf) return fail(FS_ERR_INVAL);
    if (!extent_ok(&table[i])) return fail(FS_ERR_IO);
    uint32_t n = table[i].size < max ? table[i].size : max;
    uint8_t *out = buf, sec[512];
    for (uint32_t s = 0; s * 512 < n; s++) {
        if (!ata_read(table[i].start + s, 1, sec)) return fail(FS_ERR_IO);
        uint32_t chunk = n - s * 512 > 512 ? 512 : n - s * 512;
        memcpy(out + s * 512, sec, chunk);
    }
    return (int)n;
}

/* copy a disk file to another disk path without a size limit and without a RAM buffer.
 * The destination is a new extent that is switched in only after all data is on disk. */
int fs_copy(const char *from, const char *to, bool overwrite) {
    if (gate()) return -1;
    if (!name_check(from) || !name_check(to)) return -1;
    int s = find(from);
    if (s < 0) return fail(FS_ERR_NOENT);
    if (is_dir_entry(&table[s])) return fail(FS_ERR_ISDIR);
    if (!strcmp(from, to)) return fail(FS_ERR_INVAL);
    if (!parent_ok(to)) return fail(FS_ERR_NOTDIR);
    if (!extent_ok(&table[s])) return fail(FS_ERR_IO);
    int d = find(to);
    if (d >= 0) {
        if (is_dir_entry(&table[d])) return fail(FS_ERR_ISDIR);
        if (!overwrite) return fail(FS_ERR_EXIST);
    } else { d = free_slot(); if (d < 0) return fail(FS_ERR_TABLE_FULL); }
    uint32_t size = table[s].size, need = (size + 511) / 512, cap = need ? need : 1, src = table[s].start;
    uint32_t start = alloc_extent(cap);
    if (!start) return fail(FS_ERR_NOSPC);
    uint8_t sec[512];
    for (uint32_t k = 0; k < need; k++) {
        if (!ata_read(src + k, 1, sec) || !ata_write(start + k, 1, sec)) return fail(FS_ERR_IO);
    }
    return commit_file(d, to, start, cap, size);
}

int fs_list(int idx, char *name32, uint32_t *size) {
    if (!ready || idx < 0 || !name32) return -1;
    for (int i = 0, seen = 0; i < MAX_FILES; i++) {
        if (!table[i].used) continue;
        if (seen++ == idx) {
            memcpy(name32, table[i].name, 32); name32[31] = 0;
            if (size) *size = table[i].size;
            return 0;
        }
    }
    return -1;
}

int fs_readdir(const char *path, int idx, char *name32, uint32_t *size, bool *is_dir) {
    if (!ready || idx < 0 || !name32) return -1;
    char parent[32];
    if (path && *path) {
        size_t n = strlen(path);
        if (n > 31) return -1;
        memcpy(parent, path, n + 1);
        while (n && parent[n - 1] == '/') parent[--n] = 0;
        if (!parent[0]) return -1;
        int p = find(parent);
        if (p < 0 || !is_dir_entry(&table[p])) return -1;
    } else parent[0] = 0;
    for (int i = 0, seen = 0; i < MAX_FILES; i++) {
        const char *base;
        if (!table[i].used || !direct_child(parent, table[i].name, &base)) continue;
        if (seen++ != idx) continue;
        size_t n = strlen(base);
        memset(name32, 0, 32); memcpy(name32, base, n < 31 ? n : 31);
        if (size) *size = table[i].size;
        if (is_dir) *is_dir = is_dir_entry(&table[i]);
        return 0;
    }
    return -1;
}

int fs_delete(const char *name) {
    if (gate()) return -1;
    if (!name_check(name)) return -1;
    int i = find(name);
    if (i < 0) return fail(FS_ERR_NOENT);
    if (is_dir_entry(&table[i]) && has_children(name)) return fail(FS_ERR_NOTEMPTY);
    entry_t old = table[i]; memset(&table[i], 0, sizeof(entry_t));
    if (save_entry(i)) return 0;
    table[i] = old;
    return fail(FS_ERR_IO);
}

/* ---- rename / move. A file or empty folder is one entry = one sector write. A folder that holds items is moved
 * as: create the new folder tree first, rename each file (one atomic sector write each), remove the old empty
 * folders last. At every step the tree stays valid, so a power cut loses nothing (the move is just unfinished). ---- */
static int rename_one(int i, const char *to) {
    char old[32]; memcpy(old, table[i].name, 32);
    memset(table[i].name, 0, 32); memcpy(table[i].name, to, strlen(to));
    if (save_entry(i)) return 0;
    memcpy(table[i].name, old, 32);
    return fail(FS_ERR_IO);
}
static bool under(const char *root, const char *path) {   /* path is strictly below root */
    size_t n = strlen(root);
    return !strncmp(path, root, n) && path[n] == '/';
}
int fs_rename(const char *from, const char *to) {
    if (gate()) return -1;
    if (!name_check(from) || !name_check(to)) return -1;
    int i = find(from);
    if (i < 0) return fail(FS_ERR_NOENT);
    if (!strcmp(from, to)) return fail(FS_ERR_INVAL);
    if (find(to) >= 0) { last_err = FS_ERR_EXIST; return -2; }
    if (!parent_ok(to)) return fail(FS_ERR_NOTDIR);
    if (!is_dir_entry(&table[i]) || !has_children(from)) return rename_one(i, to);
    if (under(from, to)) return fail(FS_ERR_INVAL);                 /* folder into itself */
    /* dry run: every descendant must fit its new path, and we need one free slot per folder in the tree */
    size_t fl = strlen(from), tl = strlen(to); int dirs = 1;
    for (int k = 0; k < MAX_FILES; k++) {
        if (!table[k].used || !under(from, table[k].name)) continue;
        if (tl + strlen(table[k].name) - fl > 31) return fail(FS_ERR_NAMELEN);
        if (is_dir_entry(&table[k])) dirs++;
    }
    int freeSlots = 0; for (int k = 0; k < MAX_FILES; k++) if (!table[k].used) freeSlots++;
    if (freeSlots < dirs) return fail(FS_ERR_TABLE_FULL);
    char np[40];
    if (fs_mkdir(to) < 0) return -1;
    for (int depth = 1; depth <= 16; depth++) {                     /* new folders, shallow to deep */
        for (int k = 0; k < MAX_FILES; k++) {
            if (!table[k].used || !under(from, table[k].name) || !is_dir_entry(&table[k])) continue;
            int d = 0; for (const char *c = table[k].name + fl; *c; c++) if (*c == '/') d++;
            if (d != depth) continue;
            memcpy(np, to, tl); memcpy(np + tl, table[k].name + fl, strlen(table[k].name + fl) + 1);
            if (fs_mkdir(np) < 0) return -1;
        }
    }
    for (int k = 0; k < MAX_FILES; k++) {                           /* files */
        if (!table[k].used || !under(from, table[k].name) || is_dir_entry(&table[k])) continue;
        memcpy(np, to, tl); memcpy(np + tl, table[k].name + fl, strlen(table[k].name + fl) + 1);
        if (rename_one(k, np) < 0) return -1;
    }
    for (int depth = 16; depth >= 1; depth--) {                     /* old folders, deep to shallow */
        for (int k = 0; k < MAX_FILES; k++) {
            if (!table[k].used || !under(from, table[k].name) || !is_dir_entry(&table[k])) continue;
            int d = 0; for (const char *c = table[k].name + fl; *c; c++) if (*c == '/') d++;
            if (d != depth) continue;
            if (fs_rmdir(table[k].name) < 0) return -1;
        }
    }
    return fs_rmdir(from);
}

/* ---- v8.12 streaming: partial reads, and a writer that fills a new extent sector by sector ---- */
int fs_read_at(const char *name, uint32_t off, void *buf, uint32_t n) {
    if (!ready) return fail(FS_ERR_NOFS);
    int i = find(name);
    if (i < 0) return fail(FS_ERR_NOENT);
    if (is_dir_entry(&table[i])) return fail(FS_ERR_ISDIR);
    if (n && !buf) return fail(FS_ERR_INVAL);
    if (!extent_ok(&table[i])) return fail(FS_ERR_IO);
    uint32_t size = table[i].size;
    if (off >= size) return 0;
    if (n > size - off) n = size - off;
    uint8_t *out = buf, sec[512]; uint32_t done = 0;
    while (done < n) {
        uint32_t pos = off + done, s = pos / 512, o = pos % 512, c = 512 - o;
        if (c > n - done) c = n - done;
        if (!ata_read(table[i].start + s, 1, sec)) return fail(FS_ERR_IO);
        memcpy(out + done, sec + o, c); done += c;
    }
    return (int)n;
}

static struct { bool open; int slot; char name[32]; uint32_t start, cap, total, written, fill; uint8_t sec[512]; } wr;
int fs_wopen(const char *name, uint32_t total) {
    if (gate()) return -1;
    if (wr.open) return fail(FS_ERR_INVAL);
    if (!name_check(name)) return -1;
    if (!parent_ok(name)) return fail(FS_ERR_NOTDIR);
    int i = find(name);
    if (i >= 0 && is_dir_entry(&table[i])) return fail(FS_ERR_ISDIR);
    if (i < 0) { i = free_slot(); if (i < 0) return fail(FS_ERR_TABLE_FULL); }
    uint32_t need = (total + 511) / 512, cap = need ? need : 1, start = alloc_extent(cap);
    if (!start) return fail(FS_ERR_NOSPC);
    memset(&wr, 0, sizeof wr);
    wr.open = true; wr.slot = i; memcpy(wr.name, name, strlen(name)); wr.start = start; wr.cap = cap; wr.total = total;
    return 0;
}
int fs_wwrite(const void *data, uint32_t n) {
    if (!wr.open || (n && !data) || n > wr.total - wr.written) return fail(FS_ERR_INVAL);
    const uint8_t *p = data;
    while (n) {
        uint32_t c = 512 - wr.fill; if (c > n) c = n;
        memcpy(wr.sec + wr.fill, p, c); wr.fill += c; p += c; n -= c; wr.written += c;
        if (wr.fill == 512) {
            if (!ata_write(wr.start + (wr.written - 512) / 512, 1, wr.sec)) { wr.open = false; return fail(FS_ERR_IO); }
            wr.fill = 0;
        }
    }
    return 0;
}
int fs_wclose(bool commit) {
    if (!wr.open) return fail(FS_ERR_INVAL);
    wr.open = false;
    if (!commit) return 0;
    if (wr.written != wr.total) return fail(FS_ERR_INVAL);
    if (wr.fill) {
        memset(wr.sec + wr.fill, 0, 512 - wr.fill);
        if (!ata_write(wr.start + wr.total / 512, 1, wr.sec)) return fail(FS_ERR_IO);
    }
    return commit_file(wr.slot, wr.name, wr.start, wr.cap, wr.total);
}
