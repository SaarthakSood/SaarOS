#include "system.h"

/* Recoverable Trash. A trashed SaarFS file is NOT copied or erased: it is renamed to ".trash.<id>" (fs_rename, one table write)
 * and described by a record in ".trash.idx" (original name, size, deletion time). Restore renames it back; only purge/empty
 * really delete. If power fails between the rename and the index write, the data is still on disk as an orphan ".trash.<id>". */
typedef struct { uint32_t used, id; char orig[32]; uint32_t size, when, pad[2]; } rec_t;     /* 64 bytes */
typedef struct { char magic[8]; uint32_t next_id, pad; } idxhdr_t;
static const char INDEX[] = ".trash.idx";
static rec_t rec[TRASH_MAX];
static uint32_t next_id = 1;
static bool loaded;

static void tname(char *out, uint32_t id) { ksnprintf(out, 32, ".trash.%u", id); }

static bool save_index(void) {
    static uint8_t buf[sizeof(idxhdr_t) + sizeof(rec)];
    idxhdr_t h; memset(&h, 0, sizeof h); memcpy(h.magic, "SAARTRS1", 8); h.next_id = next_id;
    memcpy(buf, &h, sizeof h); memcpy(buf + sizeof h, rec, sizeof rec);
    return fs_write(INDEX, buf, sizeof buf) == 0;
}
void trash_reload(void) {
    memset(rec, 0, sizeof rec); next_id = 1; loaded = true;
    if (!fs_ready()) return;
    static uint8_t buf[sizeof(idxhdr_t) + sizeof(rec)];
    int n = fs_read(INDEX, buf, sizeof buf);
    if (n != (int)sizeof buf) return;
    idxhdr_t h; memcpy(&h, buf, sizeof h);
    if (memcmp(h.magic, "SAARTRS1", 8)) return;
    memcpy(rec, buf + sizeof h, sizeof rec);
    next_id = h.next_id ? h.next_id : 1;
    for (int i = 0; i < TRASH_MAX; i++) if (rec[i].used) { rec[i].orig[31] = 0; if (rec[i].id >= next_id) next_id = rec[i].id + 1; }
}
static void ensure(void) { if (!loaded) trash_reload(); }
static int nth(int i) { for (int k = 0, seen = 0; k < TRASH_MAX; k++) if (rec[k].used && seen++ == i) return k; return -1; }

static uint32_t stamp(void) {
    clock_t_ c;
    if (!clock_now(&c)) return 0;
    return (uint32_t)c.m | (uint32_t)c.h << 6 | (uint32_t)c.d << 11 | (uint32_t)c.mo << 16 | (uint32_t)(c.y - 2000) << 20;
}

int trash_move(const char *name) {
    ensure();
    if (!fs_ready() || !strncmp(name, "ram/", 4) || name_is_internal(name)) return -3;
    uint32_t size = 0; char nm[32]; bool found = false;
    for (int i = 0; fs_list(i, nm, &size) == 0; i++) if (!strcmp(nm, name)) { found = true; break; }
    if (!found) return -1;
    int slot = -1;
    for (int k = 0; k < TRASH_MAX; k++) if (!rec[k].used) { slot = k; break; }
    if (slot < 0) return -2;
    char tn[32]; tname(tn, next_id);
    if (fs_rename(name, tn) != 0) return -1;
    memset(&rec[slot], 0, sizeof rec[slot]);
    rec[slot].used = 1; rec[slot].id = next_id; rec[slot].size = size; rec[slot].when = stamp();
    memcpy(rec[slot].orig, name, strlen(name));
    next_id++;
    if (!save_index()) { fs_rename(tn, name); rec[slot].used = 0; next_id--; return -1; }   /* undo: never lose track of a file */
    return 0;
}
int trash_count(void) { ensure(); int n = 0; for (int k = 0; k < TRASH_MAX; k++) if (rec[k].used) n++; return n; }
bool trash_info(int i, trash_info_t *out) {
    ensure();
    int k = nth(i); if (k < 0) return false;
    memcpy(out->name, rec[k].orig, 32); out->size = rec[k].size; out->when = rec[k].when; out->id = rec[k].id;
    return true;
}
uint32_t trash_bytes(void) { ensure(); uint32_t t = 0; for (int k = 0; k < TRASH_MAX; k++) if (rec[k].used) t += rec[k].size; return t; }

static int restore_slot(int k) {
    char tn[32]; tname(tn, rec[k].id);
    int r = fs_rename(tn, rec[k].orig);
    if (r == -2) return -2;
    if (r != 0) return -1;
    rec[k].used = 0;
    if (!save_index()) { fs_rename(rec[k].orig, tn); rec[k].used = 1; return -1; }
    return 0;
}
int trash_restore(int i) { ensure(); int k = nth(i); return k < 0 ? -1 : restore_slot(k); }
int trash_restore_all(void) {
    ensure(); int n = 0;
    for (int k = 0; k < TRASH_MAX; k++) if (rec[k].used && restore_slot(k) == 0) n++;
    return n;
}
static int purge_slot(int k) {
    char tn[32]; tname(tn, rec[k].id);
    fs_delete(tn);                                           /* an already-missing blob is fine: the record is stale */
    rec[k].used = 0;
    return 0;
}
int trash_purge(int i) { ensure(); int k = nth(i); if (k < 0) return -1; purge_slot(k); return save_index() ? 0 : -1; }
int trash_empty(void) {
    ensure(); int n = 0;
    for (int k = 0; k < TRASH_MAX; k++) if (rec[k].used) { purge_slot(k); n++; }
    if (n) save_index();
    return n;
}
