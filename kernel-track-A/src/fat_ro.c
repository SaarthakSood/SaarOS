#include "fat_ro.h"

#define FAT_EOC16 0xFFF8U
#define FAT_BAD16 0xFFF7U
#define FAT_RESERVED16 0xFFF0U
#define FAT_EOC32 0x0FFFFFF8U
#define FAT_BAD32 0x0FFFFFF7U
#define FAT_RESERVED32 0x0FFFFFF0U
#define FAT_DIRENT_SIZE 32U
#define FAT_ENTRIES_PER_SECTOR 16U
#define FAT_LFN_LAST 0x40U
#define FAT_LFN_ORD_MASK 0x1FU
#define FAT32_MAX_CLUSTERS 0x0FFFFFF0U

typedef struct { uint32_t cluster; bool fixed_root; } fat_dir_t;

static uint16_t f16(const uint8_t *p) { return (uint16_t)p[0] | ((uint16_t)p[1] << 8); }
static uint32_t f32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static void f_copy(void *dst, const void *src, size_t n) { uint8_t *d = dst; const uint8_t *s = src; for (size_t i = 0; i < n; i++) d[i] = s[i]; }
static void f_zero(void *dst, size_t n) { uint8_t *d = dst; for (size_t i = 0; i < n; i++) d[i] = 0; }
static size_t f_len(const char *s) { size_t n = 0; if (!s) return 0; while (s[n]) n++; return n; }
static char f_lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c; }
static bool f_equal(const char *a, const char *b) {
    size_t i = 0; if (!a || !b) return false;
    while (a[i] && b[i]) { if (f_lower(a[i]) != f_lower(b[i])) return false; i++; }
    return a[i] == b[i];
}
static bool f_add_u32(uint32_t a, uint32_t b, uint32_t *out) { if (!out || a > UINT32_MAX - b) return false; *out = a + b; return true; }
static bool f_mul_u32(uint32_t a, uint32_t b, uint32_t *out) { if (!out || (a != 0 && b > UINT32_MAX / a)) return false; *out = a * b; return true; }

/* one-sector cache; relative_lba is relative to the partition */
static bool f_sector(fat_vol_t *v, uint32_t relative_lba, const uint8_t **out) {
    uint32_t absolute;
    if (!v || !out || !v->mounted || relative_lba >= v->total_sectors || !f_add_u32(v->part_lba, relative_lba, &absolute)) return false;
    if (v->cache_valid && v->cache_lba == absolute) { *out = v->cache; return true; }
    v->cache_valid = 0;
    if (!v->read(v->ctx, absolute, 1, v->cache)) return false;
    v->cache_lba = absolute; v->cache_valid = 1; *out = v->cache; return true;
}
static bool f_valid_cluster(const fat_vol_t *v, uint32_t c) { return c >= 2U && c <= v->max_cluster; }

static int f_cluster_sector(const fat_vol_t *v, uint32_t cluster, uint32_t sector_index, uint32_t *out) {
    uint32_t base, rel;
    if (!v || !out) return FAT_E_ARGUMENT;
    if (!f_valid_cluster(v, cluster)) return FAT_E_CLUSTER;
    if (sector_index >= v->sectors_per_cluster) return FAT_E_RANGE;
    if (!f_mul_u32(cluster - 2U, v->sectors_per_cluster, &base) || !f_add_u32(v->data_lba, base, &rel) || !f_add_u32(rel, sector_index, &rel) || rel >= v->total_sectors) return FAT_E_RANGE;
    *out = rel; return FAT_OK;
}

/* FAT entry: 1 = next cluster, 0 = end of chain, -1 = invalid entry or I/O failure */
static int f_next_cluster(fat_vol_t *v, uint32_t cluster, uint32_t *next) {
    uint32_t byte_offset, value; const uint8_t *sector;
    if (!next || !f_valid_cluster(v, cluster)) return -1;
    if (!f_mul_u32(cluster, v->fat_type == FAT_TYPE_16 ? 2U : 4U, &byte_offset)) return -1;
    if (byte_offset / FAT_SECTOR_SIZE >= v->fat_sectors) return -1;
    if (!f_sector(v, v->fat_lba + byte_offset / FAT_SECTOR_SIZE, &sector)) return -1;
    if (v->fat_type == FAT_TYPE_16) {
        value = f16(&sector[byte_offset % FAT_SECTOR_SIZE]);
        if (value >= FAT_EOC16) return 0;
        if (value < 2 || value == FAT_BAD16 || value >= FAT_RESERVED16) return -1;
    } else {
        value = f32(&sector[byte_offset % FAT_SECTOR_SIZE]) & 0x0FFFFFFFU;
        if (value >= FAT_EOC32) return 0;
        if (value < 2 || value == FAT_BAD32 || value >= FAT_RESERVED32) return -1;
    }
    if (!f_valid_cluster(v, value)) return -1;
    *next = value; return 1;
}

/* Chain walker with loop detection: remembers the last 16 clusters (catches short loops at once) and uses Brent's checkpoint (catches long loops), plus a hard step limit. */
typedef struct { uint32_t hist[16]; unsigned n, head; uint32_t checkpoint, power, lam, steps; } f_walk_t;
static void f_walk_init(f_walk_t *w, uint32_t c) { w->hist[0] = c; w->n = 1; w->head = 1; w->checkpoint = c; w->power = 1; w->lam = 0; w->steps = 0; }
static int f_walk_next(fat_vol_t *v, f_walk_t *w, uint32_t *cluster) {   /* 1 ok, 0 end of chain, -1 corrupt / loop */
    uint32_t nx; int rc = f_next_cluster(v, *cluster, &nx);
    if (rc <= 0) return rc;
    for (unsigned i = 0; i < w->n; i++) if (w->hist[i] == nx) return -1;
    if (nx == w->checkpoint || ++w->steps > v->cluster_count) return -1;
    w->hist[w->head] = nx; w->head = (w->head + 1) % 16; if (w->n < 16) w->n++;
    if (++w->lam == w->power) { w->checkpoint = nx; w->power <<= 1; w->lam = 0; }
    *cluster = nx; return 1;
}

int fat_mount(fat_vol_t *v, fat_read_fn rd, void *ctx, uint32_t part_lba) {
    uint8_t boot[FAT_SECTOR_SIZE];
    uint32_t total, fat_size, root_sectors, overhead, clusters;
    if (!v || !rd) return FAT_E_ARGUMENT;
    f_zero(v, sizeof *v);
    if (!rd(ctx, part_lba, 1, boot)) return FAT_E_IO;
    if (boot[510] != 0x55 || boot[511] != 0xAA) return FAT_E_BPB;
    uint16_t bytes_per_sector = f16(&boot[11]), reserved = f16(&boot[14]), root_entries = f16(&boot[17]), fat_size16 = f16(&boot[22]);
    uint8_t spc = boot[13], fat_count = boot[16];
    total = f16(&boot[19]); if (total == 0) total = f32(&boot[32]);
    if (total == 0 || bytes_per_sector != FAT_SECTOR_SIZE || reserved == 0 || fat_count == 0 || fat_count > 4) return FAT_E_BPB;
    if (spc == 0 || (spc & (spc - 1U)) != 0 || spc > 128) return FAT_E_BPB;
    if (total > UINT32_MAX - part_lba) return FAT_E_RANGE;
    fat_size = fat_size16; if (fat_size == 0) fat_size = f32(&boot[36]);
    if (fat_size == 0) return FAT_E_BPB;
    if (!f_mul_u32(root_entries, FAT_DIRENT_SIZE, &root_sectors)) return FAT_E_BPB;
    root_sectors = (root_sectors + FAT_SECTOR_SIZE - 1U) / FAT_SECTOR_SIZE;
    if (!f_mul_u32(fat_count, fat_size, &overhead) || !f_add_u32(reserved, overhead, &overhead) || !f_add_u32(overhead, root_sectors, &overhead) || overhead >= total) return FAT_E_BPB;
    clusters = (total - overhead) / spc;
    if (clusters < 4085U) return FAT_E_UNSUPPORTED;                       /* FAT12 */
    uint8_t type;
    if (clusters < 65525U) { type = FAT_TYPE_16; if (fat_size16 == 0 || root_entries == 0) return FAT_E_BPB; }
    else { type = FAT_TYPE_32; if (fat_size16 != 0 || root_entries != 0 || f16(&boot[42]) != 0) return FAT_E_BPB; if (clusters > FAT32_MAX_CLUSTERS) return FAT_E_UNSUPPORTED; }
    /* the FAT must have room for every cluster entry (plus reserved entries 0 and 1) */
    uint32_t req_entries, req_bytes, avail_bytes, max_cluster;
    if (!f_add_u32(clusters, 2U, &req_entries) || !f_mul_u32(req_entries, type == FAT_TYPE_16 ? 2U : 4U, &req_bytes) || !f_mul_u32(fat_size, FAT_SECTOR_SIZE, &avail_bytes) || req_bytes > avail_bytes) return FAT_E_BPB;
    if (overhead >= total || !f_add_u32(clusters, 1U, &max_cluster)) return FAT_E_BPB;
    uint32_t root_cluster = 0;
    if (type == FAT_TYPE_32) { root_cluster = f32(&boot[44]) & 0x0FFFFFFFU; if (root_cluster < 2U || root_cluster > max_cluster) return FAT_E_BPB; }
    v->read = rd; v->ctx = ctx; v->part_lba = part_lba; v->total_sectors = total; v->reserved_sectors = reserved; v->fat_count = fat_count;
    v->fat_sectors = fat_size; v->fat_lba = reserved; v->root_entries = root_entries; v->root_dir_sectors = root_sectors;
    v->data_lba = overhead; v->root_dir_lba = overhead - root_sectors; v->root_cluster = root_cluster;
    v->sectors_per_cluster = spc; v->cluster_count = clusters; v->max_cluster = max_cluster; v->fat_type = type; v->cache_valid = 0; v->mounted = 1;
    return FAT_OK;
}

static uint8_t f_lfn_checksum(const uint8_t *s) { uint8_t sum = 0; for (unsigned i = 0; i < 11; i++) sum = (uint8_t)(((sum & 1U) ? 0x80U : 0U) + (sum >> 1) + s[i]); return sum; }
static void f_lfn_reset(fat_vol_t *v) { v->lfn_valid = 0; v->lfn_expected = 0; v->lfn_total = 0; v->lfn_checksum = 0; for (unsigned i = 0; i < 260; i++) v->lfn_units[i] = 0xFFFFU; }
static void f_lfn_fragment(fat_vol_t *v, const uint8_t *e) {
    uint8_t ord = e[0] & FAT_LFN_ORD_MASK;
    if (ord == 0 || ord > 20 || e[11] != FAT_ATTR_LFN || e[12] != 0 || f16(&e[26]) != 0) { f_lfn_reset(v); return; }
    if (e[0] & FAT_LFN_LAST) { f_lfn_reset(v); v->lfn_valid = 1; v->lfn_total = ord; v->lfn_expected = ord; v->lfn_checksum = e[13]; }
    if (!v->lfn_valid || ord != v->lfn_expected || e[13] != v->lfn_checksum) { f_lfn_reset(v); return; }
    static const uint8_t pos[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
    uint32_t base = ((uint32_t)ord - 1U) * 13U;
    for (unsigned i = 0; i < 13; i++) v->lfn_units[base + i] = f16(&e[pos[i]]);
    v->lfn_expected--;
}
static char f_ascii(uint8_t c) { return (c >= 0x20 && c < 0x7F) ? (char)c : '?'; }     /* OEM-codepage bytes become '?' */
static void f_short_name(const uint8_t *e, char *out) {
    size_t pos = 0;
    for (unsigned i = 0; i < 8; i++) { uint8_t c = e[i]; if (c == ' ') break; if (c == 0x05) c = 0xE5; char ch = f_ascii(c); if (e[12] & 0x08) ch = f_lower(ch); out[pos++] = ch; }
    if (e[8] != ' ') { out[pos++] = '.'; for (unsigned i = 8; i < 11; i++) { uint8_t c = e[i]; if (c == ' ') break; char ch = f_ascii(c); if (e[12] & 0x10) ch = f_lower(ch); out[pos++] = ch; } }
    out[pos] = '\0';
}
static bool f_is_visible_short(const uint8_t *e) { return e[0] != 0xE5 && e[0] != 0 && e[11] != FAT_ATTR_LFN && !(e[11] & FAT_ATTR_VOLUME); }
static void f_lfn_to_name(const fat_vol_t *v, char out[FAT_MAX_NAME]) {
    size_t pos = 0; uint32_t limit = (uint32_t)v->lfn_total * 13U; if (limit > 260U) limit = 260U;
    for (uint32_t i = 0; i < limit && pos < FAT_MAX_NAME - 1U; i++) { uint16_t c = v->lfn_units[i]; if (c == 0 || c == 0xFFFFU) break; out[pos++] = c <= 0x7FU ? (char)c : '?'; }
    out[pos] = '\0';
}
static bool f_make_entry(fat_vol_t *v, const uint8_t *raw, fat_ent_t *out) {
    char sn[16]; uint32_t cluster;
    if (!f_is_visible_short(raw)) return false;
    f_short_name(raw, sn);
    if (f_equal(sn, ".") || f_equal(sn, "..")) { f_lfn_reset(v); return false; }
    if (v->lfn_valid && v->lfn_expected == 0 && v->lfn_checksum == f_lfn_checksum(raw)) f_lfn_to_name(v, out->name);
    else { size_t n = f_len(sn); if (n >= FAT_MAX_NAME) n = FAT_MAX_NAME - 1U; f_copy(out->name, sn, n); out->name[n] = '\0'; }
    cluster = (uint32_t)f16(&raw[26]);
    if (v->fat_type == FAT_TYPE_32) cluster |= (uint32_t)(f16(&raw[20]) & 0x0FFFU) << 16;
    out->cluster = cluster; out->size = f32(&raw[28]); out->is_dir = (raw[11] & FAT_ATTR_DIRECTORY) != 0;
    f_lfn_reset(v); return true;
}

/* Sequential directory cursor: remembers its place in the cluster chain, so listing is linear (the draft re-walked the chain for every slot) and loops are caught. */
typedef struct { fat_dir_t dir; uint32_t slot, cluster; f_walk_t walk; } f_cursor_t;
static void f_cursor_init(f_cursor_t *c, const fat_dir_t *dir) { c->dir = *dir; c->slot = 0; c->cluster = dir->cluster; if (!dir->fixed_root) f_walk_init(&c->walk, dir->cluster); }
static int f_cursor_read(fat_vol_t *v, f_cursor_t *c, uint8_t out[FAT_DIRENT_SIZE]) {   /* 1 entry, 0 end of directory, -1 error */
    uint32_t sector, in_sector; const uint8_t *data;
    if (c->dir.fixed_root) {
        if (c->slot >= v->root_entries) return 0;
        sector = v->root_dir_lba + c->slot / FAT_ENTRIES_PER_SECTOR; in_sector = c->slot % FAT_ENTRIES_PER_SECTOR;
    } else {
        uint32_t per_cluster = (uint32_t)v->sectors_per_cluster * FAT_ENTRIES_PER_SECTOR;
        if (c->slot != 0 && c->slot % per_cluster == 0) { int rc = f_walk_next(v, &c->walk, &c->cluster); if (rc == 0) return 0; if (rc < 0) return -1; }
        uint32_t in_cluster = c->slot % per_cluster;
        if (!f_valid_cluster(v, c->cluster) || f_cluster_sector(v, c->cluster, in_cluster / FAT_ENTRIES_PER_SECTOR, &sector) != FAT_OK) return -1;
        in_sector = in_cluster % FAT_ENTRIES_PER_SECTOR;
    }
    if (!f_sector(v, sector, &data)) return -1;
    f_copy(out, &data[in_sector * FAT_DIRENT_SIZE], FAT_DIRENT_SIZE); c->slot++; return 1;
}
static fat_dir_t f_root_dir(const fat_vol_t *v) { fat_dir_t d; d.fixed_root = v->fat_type == FAT_TYPE_16; d.cluster = v->root_cluster; return d; }

static int f_lookup(fat_vol_t *v, const fat_dir_t *dir, const char *name, fat_ent_t *out) {
    uint8_t raw[FAT_DIRENT_SIZE]; f_cursor_t cur;
    if (!name || !out) return FAT_E_ARGUMENT;
    f_lfn_reset(v); f_cursor_init(&cur, dir);
    for (;;) {
        int rc = f_cursor_read(v, &cur, raw);
        if (rc == 0 || (rc > 0 && raw[0] == 0)) break;
        if (rc < 0) return FAT_E_CHAIN;
        if (raw[0] == 0xE5) { f_lfn_reset(v); continue; }
        if (raw[11] == FAT_ATTR_LFN) { f_lfn_fragment(v, raw); continue; }
        fat_ent_t cand; f_zero(&cand, sizeof cand);
        if (!f_make_entry(v, raw, &cand)) continue;
        if (f_equal(cand.name, name)) { *out = cand; return FAT_OK; }
    }
    return FAT_E_NOT_FOUND;
}
static int f_dir_open(fat_vol_t *v, const fat_ent_t *ent, fat_dir_t *out) {
    if (!ent || !out || !ent->is_dir) return FAT_E_NOT_DIR;
    if (!f_valid_cluster(v, ent->cluster)) return FAT_E_CLUSTER;
    out->cluster = ent->cluster; out->fixed_root = false; return FAT_OK;
}
static int f_resolve(fat_vol_t *v, const char *path, fat_ent_t *out, bool *is_root) {
    fat_dir_t current; fat_ent_t found; size_t length, pos = 0;
    if (!v || !path || !out) return FAT_E_ARGUMENT;
    length = f_len(path);
    if (length >= FAT_MAX_PATH || path[0] == '/') return FAT_E_PATH;
    if (is_root) *is_root = length == 0;
    if (length == 0) { f_zero(out, sizeof *out); out->is_dir = true; out->cluster = v->root_cluster; return FAT_OK; }
    current = f_root_dir(v); f_zero(&found, sizeof found);
    while (pos < length) {
        char comp[FAT_MAX_NAME]; size_t n = 0;
        while (pos < length && path[pos] == '/') pos++;
        if (pos >= length) break;
        while (pos < length && path[pos] != '/') { if (n >= FAT_MAX_NAME - 1U) return FAT_E_PATH; comp[n++] = path[pos++]; }
        comp[n] = '\0';
        if (n == 0 || f_equal(comp, ".") || f_equal(comp, "..")) return FAT_E_PATH;
        int rc = f_lookup(v, &current, comp, &found);
        if (rc != FAT_OK) return rc;
        while (pos < length && path[pos] == '/') pos++;
        if (pos < length) { rc = f_dir_open(v, &found, &current); if (rc != FAT_OK) return rc; }
    }
    *out = found; if (is_root) *is_root = false; return FAT_OK;
}

int fat_readdir(fat_vol_t *v, const char *path, int idx, fat_ent_t *out) {
    fat_ent_t de; fat_dir_t dir; uint8_t raw[FAT_DIRENT_SIZE]; f_cursor_t cur; int visible = 0; bool root;
    if (!v || !path || !out || !v->mounted || idx < 0) return -1;
    if (f_resolve(v, path, &de, &root) != FAT_OK || !de.is_dir) return -1;
    if (root) dir = f_root_dir(v); else if (f_dir_open(v, &de, &dir) != FAT_OK) return -1;
    f_lfn_reset(v); f_cursor_init(&cur, &dir);
    for (;;) {
        int rc = f_cursor_read(v, &cur, raw);
        if (rc <= 0 || raw[0] == 0) return -1;
        if (raw[0] == 0xE5) { f_lfn_reset(v); continue; }
        if (raw[11] == FAT_ATTR_LFN) { f_lfn_fragment(v, raw); continue; }
        fat_ent_t cand; f_zero(&cand, sizeof cand);
        if (!f_make_entry(v, raw, &cand)) continue;
        if (visible == idx) { *out = cand; return 0; }
        visible++;
    }
}
int fat_stat(fat_vol_t *v, const char *path, fat_ent_t *out) {
    if (!v || !out || !v->mounted) return FAT_E_ARGUMENT;
    return f_resolve(v, path, out, NULL);
}

int fat_read(fat_vol_t *v, const char *path, uint32_t off, void *buf, uint32_t max) {
    fat_ent_t ent; uint32_t cluster, cluster_bytes, skip, in_cluster, remaining, idx = 0, copied = 0; f_walk_t walk; uint8_t *dst = buf;
    if (!v || !v->mounted || !path) return FAT_E_ARGUMENT;
    if (max != 0 && !buf) return FAT_E_ARGUMENT;
    if (max == 0) return 0;
    int rc = fat_stat(v, path, &ent);
    if (rc != FAT_OK) return rc;
    if (ent.is_dir) return FAT_E_NOT_DIR;
    if (off >= ent.size) return 0;
    if (!f_valid_cluster(v, ent.cluster)) return FAT_E_CLUSTER;
    if (!f_mul_u32(v->sectors_per_cluster, FAT_SECTOR_SIZE, &cluster_bytes)) return FAT_E_RANGE;
    remaining = ent.size - off; if (max < remaining) remaining = max; if (remaining > 0x7FFFFFFFU) remaining = 0x7FFFFFFFU;
    skip = off / cluster_bytes; in_cluster = off % cluster_bytes;
    cluster = ent.cluster;
    if (v->fwalk_valid && v->fwalk_start == ent.cluster && v->fwalk_idx <= skip) { cluster = v->fwalk_cluster; idx = v->fwalk_idx; }   /* continue a sequential read */
    f_walk_init(&walk, cluster);
    while (idx < skip) { if (f_walk_next(v, &walk, &cluster) != 1) return FAT_E_CHAIN; idx++; }
    while (copied < remaining) {
        uint32_t sector, amount, avail; const uint8_t *data;
        rc = f_cluster_sector(v, cluster, in_cluster / FAT_SECTOR_SIZE, &sector);
        if (rc != FAT_OK) return rc;
        if (!f_sector(v, sector, &data)) return FAT_E_IO;
        amount = FAT_SECTOR_SIZE - in_cluster % FAT_SECTOR_SIZE; avail = remaining - copied; if (amount > avail) amount = avail;
        f_copy(dst + copied, data + in_cluster % FAT_SECTOR_SIZE, amount);
        copied += amount; in_cluster += amount;
        if (in_cluster == cluster_bytes && copied < remaining) {
            if (f_walk_next(v, &walk, &cluster) != 1) return FAT_E_CHAIN;
            idx++; in_cluster = 0;
        }
    }
    v->fwalk_valid = 1; v->fwalk_start = ent.cluster; v->fwalk_idx = idx; v->fwalk_cluster = cluster;
    return (int)copied;
}

const char *fat_strerror(int error) {
    switch (error) {
    case FAT_OK: return "Success";
    case FAT_E_ARGUMENT: return "Invalid argument";
    case FAT_E_IO: return "Block read failed";
    case FAT_E_BPB: return "Invalid BIOS parameter block";
    case FAT_E_UNSUPPORTED: return "Unsupported FAT volume";
    case FAT_E_RANGE: return "Sector or offset out of range";
    case FAT_E_CLUSTER: return "Invalid cluster";
    case FAT_E_CHAIN: return "Corrupt or looping cluster chain";
    case FAT_E_NOT_DIR: return "Not a directory";
    case FAT_E_NOT_FOUND: return "Path not found";
    case FAT_E_CORRUPT: return "Corrupt filesystem";
    case FAT_E_PATH: return "Invalid path";
    default: return "Unknown FAT error";
    }
}
