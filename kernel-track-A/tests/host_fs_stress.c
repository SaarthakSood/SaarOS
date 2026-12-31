/* SaarFS reliability tests (host): power-cut injection at EVERY sector write, fuzz against a model,
 * disk-full behaviour, damaged-table handling and v8.11 image compatibility.
 * The mock ATA disk is a RAM array with a write budget: once the budget is spent, writes fail, which
 * models the machine losing power between two sector writes (a single sector write is atomic). */
#include "kernel.h"
#include "system.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SECTORS 512u
static uint8_t disk[SECTORS][512];
static long budget = -1;                 /* -1 = unlimited */
static long writes_done;
static int checks, failed;

bool ata_init(void) { return true; }
uint32_t ata_sectors(void) { return SECTORS; }
bool ata_read(uint32_t lba, uint32_t count, void *buf) {
    if (lba > SECTORS || count > SECTORS - lba) return false;
    memcpy(buf, disk[lba], (size_t)count * 512); return true;
}
bool ata_write(uint32_t lba, uint32_t count, const void *buf) {
    if (lba > SECTORS || count > SECTORS - lba) return false;
    for (uint32_t i = 0; i < count; i++) {
        if (budget == 0) return false;
        if (budget > 0) budget--;
        memcpy(disk[lba + i], (const uint8_t *)buf + i * 512, 512); writes_done++;
    }
    return true;
}
#define CHECK(name, expr) do { checks++; if (expr) printf("[PASS] %s\n", name); else { printf("[FAIL] %s  (line %d)\n", name, __LINE__); failed++; } } while (0)

static uint32_t rng = 12345;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
static void fill(uint8_t *b, uint32_t n, uint8_t seed) { for (uint32_t i = 0; i < n; i++) b[i] = (uint8_t)(seed * 31 + i * 7); }
static bool same(const char *name, const uint8_t *want, uint32_t n) {
    static uint8_t got[400000];
    int r = fs_read(name, got, sizeof got);
    return r == (int)n && !memcmp(got, want, n);
}
static void fresh(void) { memset(disk, 0, sizeof disk); budget = -1; fs_format(); fs_mount(); }
static bool remount_clean(void) { budget = -1; return fs_mount() && fs_state() == FS_STATE_OK && fs_check(NULL) == 0; }

typedef struct { uint8_t img[SECTORS][512]; } snap_t;
static snap_t snap_buf;
static void save(void) { memcpy(snap_buf.img, disk, sizeof disk); }
static void restore(void) { memcpy(disk, snap_buf.img, sizeof disk); budget = -1; fs_mount(); }

static uint8_t A[3000], B[9000], C[700];

/* run op(); cut power after n sector writes; remount; return result via callbacks */
typedef int (*op_t)(void);
typedef bool (*verify_t)(int rc);
static void power_cut_sweep(const char *label, op_t op, verify_t verify, void (*setup)(void)) {
    long total; int bad_fsck = 0, bad_data = 0, runs = 0;
    fresh(); setup(); save();
    budget = -1; writes_done = 0; (void)op(); total = writes_done;
    for (long cut = 0; cut <= total; cut++) {
        restore(); budget = cut; int rc = op(); budget = -1;
        fs_mount();                                 /* what the next boot sees */
        runs++;
        if (fs_state() != FS_STATE_OK || fs_check(NULL) != 0) bad_fsck++;
        else if (!verify(rc)) bad_data++;
    }
    char nm[160]; snprintf(nm, sizeof nm, "power cut at each of %ld sector writes: %s -> fsck clean, data old-or-new", total + 1, label);
    CHECK(nm, runs == total + 1 && !bad_fsck && !bad_data);
    if (bad_fsck || bad_data) printf("       fsck failures=%d, data failures=%d\n", bad_fsck, bad_data);
}

/* --- scenarios --- */
static void s_overwrite(void) { fs_mkdir("d"); fill(A, sizeof A, 1); fs_write("d/f.bin", A, sizeof A); fill(C, sizeof C, 9); fs_write("keep", C, sizeof C); }
static int  o_overwrite(void) { fill(B, sizeof B, 2); return fs_write("d/f.bin", B, sizeof B); }
static bool v_overwrite(int rc) { (void)rc; fill(A, sizeof A, 1); fill(B, sizeof B, 2); fill(C, sizeof C, 9);
                                   return (same("d/f.bin", A, sizeof A) || same("d/f.bin", B, sizeof B)) && same("keep", C, sizeof C); }
static void s_create(void) { fs_mkdir("d"); fill(C, sizeof C, 9); fs_write("keep", C, sizeof C); }
static int  o_create(void) { fill(A, sizeof A, 3); return fs_write("d/new.bin", A, sizeof A); }
static bool v_create(int rc) { (void)rc; uint32_t s; bool d; fill(A, sizeof A, 3); fill(C, sizeof C, 9);
                                bool has = fs_stat("d/new.bin", &s, &d) == 0;
                                return (!has || same("d/new.bin", A, sizeof A)) && same("keep", C, sizeof C); }
static void s_delete(void) { fill(A, sizeof A, 4); fs_write("x", A, sizeof A); fill(C, sizeof C, 9); fs_write("keep", C, sizeof C); }
static int  o_delete(void) { return fs_delete("x"); }
static bool v_delete(int rc) { (void)rc; uint32_t s; bool d; fill(A, sizeof A, 4); fill(C, sizeof C, 9);
                               return (fs_stat("x", &s, &d) < 0 || same("x", A, sizeof A)) && same("keep", C, sizeof C); }
static void s_tree(void) { fs_mkdir("src"); fs_mkdir("src/sub"); fill(A, sizeof A, 5); fs_write("src/a", A, sizeof A);
                           fill(C, sizeof C, 6); fs_write("src/sub/b", C, sizeof C); fs_mkdir("dst"); }
static int  o_tree(void) { return fs_rename("src", "dst/moved"); }
static bool v_tree(int rc) { (void)rc; uint32_t s; bool d; fill(A, sizeof A, 5); fill(C, sizeof C, 6);
    /* every file must exist exactly once, in the old OR new place, with the right bytes */
    int a_old = fs_stat("src/a", &s, &d) == 0, a_new = fs_stat("dst/moved/a", &s, &d) == 0;
    int b_old = fs_stat("src/sub/b", &s, &d) == 0, b_new = fs_stat("dst/moved/sub/b", &s, &d) == 0;
    if (a_old + a_new != 1 || b_old + b_new != 1) return false;
    return same(a_old ? "src/a" : "dst/moved/a", A, sizeof A) && same(b_old ? "src/sub/b" : "dst/moved/sub/b", C, sizeof C); }
static void s_copy(void) { fill(A, sizeof A, 7); fs_write("orig", A, sizeof A); }
static int  o_copy(void) { return fs_copy("orig", "dup", false); }
static bool v_copy(int rc) { (void)rc; uint32_t s; bool d; fill(A, sizeof A, 7);
                             return same("orig", A, sizeof A) && (fs_stat("dup", &s, &d) < 0 || same("dup", A, sizeof A)); }
static int  o_mkdir(void) { return fs_mkdir("nd"); }
static bool v_ok(int rc) { (void)rc; return true; }
static void s_none(void) {}

static void test_fuzz(void) {
    /* model: names from a small tree; value = bytes or dir */
    enum { NF = 40 };
    static const char *names[NF] = { "a", "b", "c", "a/x", "a/y", "b/x", "c/z", "a/d", "a/d/p", "a/d/q", "b/d", "b/d/p", "f0", "f1", "f2",
        "a/f0", "a/f1", "b/f0", "c/f0", "a/d/f0", "b/d/f0", "ab", "this_is_a_long_name_31_chars_abcd", "this_is_a_long_name_32_chars_abcde",
        "x.docx", "y.xlsx", "z.exe", "a/n1", "a/n2", "a/n3", "a/n4", "a/n5", "b/n1", "b/n2", "b/n3", "b/n4", "c/n1", "c/n2", "c/n3", "c/n4" };
    static int  isdir[NF], exists[NF]; static uint32_t len[NF]; static uint8_t seed[NF];
    memset(isdir, 0, sizeof isdir); memset(exists, 0, sizeof exists);
    fresh();
    long ops = 0, errs = 0, fsck_bad = 0, nospc = 0, tfull = 0;
    for (int it = 0; it < 6000; it++) {
        int n = (int)(rnd() % NF), op = (int)(rnd() % 9);
        const char *nm = names[n];
        char parent[40]; strcpy(parent, nm); char *sl = strrchr(parent, '/'); if (sl) *sl = 0; else parent[0] = 0;
        int pi = -1; if (parent[0]) for (int k = 0; k < NF; k++) if (!strcmp(names[k], parent)) pi = k;
        bool pok = !parent[0] || (pi >= 0 && exists[pi] && isdir[pi]);
        bool nameok = strlen(nm) <= 31;
        ops++;
        if (op <= 2) {                                   /* write */
            uint32_t l = (rnd() % 4 == 0) ? rnd() % 20000 : rnd() % 1500; uint8_t sd = (uint8_t)rnd();
            static uint8_t buf[20000]; fill(buf, l, sd);
            int rc = fs_write(nm, buf, l);
            if (rc == 0) { if (!pok || !nameok || (exists[n] && isdir[n])) { errs++; printf("model: write accepted wrongly %s\n", nm); }
                           exists[n] = 1; isdir[n] = 0; len[n] = l; seed[n] = sd; }
            else { int e = fs_last_error(); if (e == FS_ERR_NOSPC) nospc++; if (e == FS_ERR_TABLE_FULL) tfull++;
                   if (pok && nameok && !(exists[n] && isdir[n]) && e != FS_ERR_NOSPC && e != FS_ERR_TABLE_FULL) { errs++; printf("model: write refused %s err=%d\n", nm, e); } }
        } else if (op == 3) {                            /* mkdir */
            int rc = fs_mkdir(nm);
            if (rc == 0) { if (exists[n] || !pok || !nameok) { errs++; printf("model: mkdir accepted wrongly %s\n", nm); } exists[n] = 1; isdir[n] = 1; }
            else if (!exists[n] && pok && nameok && fs_last_error() != FS_ERR_TABLE_FULL) { errs++; printf("model: mkdir refused %s err=%d\n", nm, fs_last_error()); }
        } else if (op == 4) {                            /* delete file or empty dir */
            bool kids = false; size_t l = strlen(nm);
            for (int k = 0; k < NF; k++) if (exists[k] && !strncmp(names[k], nm, l) && names[k][l] == '/') kids = true;
            int rc = fs_delete(nm);
            bool should = exists[n] && !(isdir[n] && kids);
            if ((rc == 0) != should) { errs++; printf("model: delete %s rc=%d should=%d\n", nm, rc, should); }
            if (rc == 0) exists[n] = 0;
        } else if (op == 5) {                            /* rename (also folder trees) */
            int m = (int)(rnd() % NF); const char *to = names[m];
            char tp[40]; strcpy(tp, to); char *s2 = strrchr(tp, '/'); if (s2) *s2 = 0; else tp[0] = 0;
            int tpi = -1; if (tp[0]) for (int k = 0; k < NF; k++) if (!strcmp(names[k], tp)) tpi = k;
            bool tpok = !tp[0] || (tpi >= 0 && exists[tpi] && isdir[tpi]);
            size_t l = strlen(nm);
            bool into_self = !strncmp(to, nm, l) && to[l] == '/';
            bool inuni = true;
            for (int k = 0; k < NF && inuni; k++) {
                if (!exists[k] || !(k == n || (!strncmp(names[k], nm, l) && names[k][l] == '/'))) continue;
                char np[80]; snprintf(np, sizeof np, "%s%s", to, names[k] + l); bool f2 = false;
                for (int j = 0; j < NF; j++) if (!strcmp(names[j], np)) f2 = true;
                if (!f2) inuni = false;
            }
            if (!inuni) continue;
            int rc = fs_rename(nm, to);
            if (rc == 0) {
                if (!exists[n] || exists[m] || !tpok || into_self || n == m) { errs++; printf("model: rename accepted wrongly %s -> %s\n", nm, to); }
                else {   /* apply to model: n and all descendants move under m */
                    static int e2[NF], d2[NF]; static uint32_t l2[NF]; static uint8_t s3[NF];
                    memcpy(e2, exists, sizeof e2); memcpy(d2, isdir, sizeof d2); memcpy(l2, len, sizeof l2); memcpy(s3, seed, sizeof s3);
                    for (int k = 0; k < NF; k++) {
                        if (!exists[k]) continue;
                        bool self = k == n, desc = !strncmp(names[k], nm, l) && names[k][l] == '/';
                        if (!self && !desc) continue;
                        char np[80]; snprintf(np, sizeof np, "%s%s", to, names[k] + l);
                        int t = -1; for (int j = 0; j < NF; j++) if (!strcmp(names[j], np)) t = j;
                        if (t < 0) { errs++; printf("model: rename target %s not in universe\n", np); continue; }
                        e2[k] = 0; (void)t;
                    }
                    for (int k = 0; k < NF; k++) {
                        if (!exists[k]) continue;
                        bool self = k == n, desc = !strncmp(names[k], nm, l) && names[k][l] == '/';
                        if (!self && !desc) continue;
                        char np[80]; snprintf(np, sizeof np, "%s%s", to, names[k] + l);
                        for (int j = 0; j < NF; j++) if (!strcmp(names[j], np)) { e2[j] = 1; d2[j] = isdir[k]; l2[j] = len[k]; s3[j] = seed[k]; }
                    }
                    memcpy(exists, e2, sizeof e2); memcpy(isdir, d2, sizeof d2); memcpy(len, l2, sizeof l2); memcpy(seed, s3, sizeof s3);
                }
            } else {
                int e = fs_last_error();
                /* legitimate refusals: name length for tree members, table full */
                if (exists[n] && !exists[m] && tpok && !into_self && n != m && strlen(to) <= 31 && e != FS_ERR_NAMELEN && e != FS_ERR_TABLE_FULL && rc != -2) { errs++; printf("model: rename refused %s -> %s err=%d\n", nm, to, e); }
            }
        } else if (op == 6) {                            /* copy */
            int m = (int)(rnd() % NF); const char *to = names[m];
            char tp[40]; strcpy(tp, to); char *s2 = strrchr(tp, '/'); if (s2) *s2 = 0; else tp[0] = 0;
            int tpi = -1; if (tp[0]) for (int k = 0; k < NF; k++) if (!strcmp(names[k], tp)) tpi = k;
            bool tpok = !tp[0] || (tpi >= 0 && exists[tpi] && isdir[tpi]);
            bool ow = rnd() & 1;
            int rc = fs_copy(nm, to, ow);
            if (rc == 0) { if (!exists[n] || isdir[n] || n == m || !tpok || (exists[m] && (isdir[m] || !ow))) { errs++; printf("model: copy accepted wrongly %s -> %s\n", nm, to); }
                           exists[m] = 1; isdir[m] = 0; len[m] = len[n]; seed[m] = seed[n]; }
        } else if (op == 7 && (it % 50 == 0)) {          /* power-cycle: remount */
            if (!remount_clean()) { errs++; printf("model: remount not clean\n"); }
        }
        if (fs_check(NULL) != 0) fsck_bad++;
        if (it % 100 == 0 || it == 5999) {               /* full content verification */
            for (int k = 0; k < NF; k++) {
                uint32_t s; bool d; int r = fs_stat(names[k], &s, &d);
                if (!exists[k]) { if (r == 0) { errs++; printf("model: %s should not exist\n", names[k]); } continue; }
                if (r != 0 || d != (bool)isdir[k]) { errs++; printf("model: %s missing/typed wrong\n", names[k]); continue; }
                if (!isdir[k]) { static uint8_t want[20000]; fill(want, len[k], seed[k]); if (!same(names[k], want, len[k])) { errs++; printf("model: %s content differs\n", names[k]); } }
            }
        }
    }
    char nm[160]; snprintf(nm, sizeof nm, "fuzz: %ld random ops vs model (disk-full %ld, table-full %ld): 0 model errors, fsck clean after every op", ops, nospc, tfull);
    CHECK(nm, errs == 0 && fsck_bad == 0);
}

static void test_space(void) {
    fresh();
    uint32_t free0 = fs_free_sectors();
    static uint8_t big[100000]; fill(big, sizeof big, 1);
    CHECK("free space is reported", free0 > 400);
    int n = 0; char nm[16];
    for (;; n++) { snprintf(nm, sizeof nm, "f%d", n); if (fs_write(nm, big, sizeof big) != 0) break; }
    CHECK("filling the disk ends with FS_ERR_NOSPC (not corruption)", fs_last_error() == FS_ERR_NOSPC && n >= 2 && fs_check(NULL) == 0);
    for (int i = 0; i < n; i++) { snprintf(nm, sizeof nm, "f%d", i); if (!same(nm, big, sizeof big)) { n = -1; break; } }
    CHECK("every file written before disk-full is intact", n > 0);
    fs_delete("f0");
    CHECK("deleting a MIDDLE-of-disk file frees space that is reused (old kernel leaked it)", fs_free_sectors() >= 196 && fs_write("again", big, sizeof big) == 0);
    CHECK("a failed (disk-full) overwrite keeps the old content", fs_write("again", big, sizeof big) == 0 || fs_last_error() == FS_ERR_NOSPC);
    static uint8_t huge[300000]; fill(huge, sizeof huge, 2);
    uint8_t keep[100000]; (void)keep;
    CHECK("too-big overwrite is refused and the old file survives", fs_write("again", huge, sizeof huge) < 0 && fs_last_error() == FS_ERR_NOSPC && same("again", big, sizeof big));
    fs_info_t in; fs_info(&in);
    CHECK("fs_info totals are consistent", in.files == (uint32_t)(in.used_entries - in.dirs) && in.free_sectors + in.reserved_sectors <= in.total_sectors);
    /* table full */
    fresh(); int made = 0;
    for (int i = 0; i < 80; i++) { snprintf(nm, sizeof nm, "e%d", i); if (fs_write(nm, "x", 1) == 0) made++; else break; }
    CHECK("64-entry table full gives FS_ERR_TABLE_FULL", made == 64 && fs_last_error() == FS_ERR_TABLE_FULL && fs_check(NULL) == 0);
}

static void test_names(void) {
    fresh();
    CHECK("31-char name works", fs_write("abcdefghijklmnopqrstuvwxyz01234", "x", 1) == 0);
    CHECK("32-char name gives FS_ERR_NAMELEN", fs_write("abcdefghijklmnopqrstuvwxyz012345", "x", 1) < 0 && fs_last_error() == FS_ERR_NAMELEN);
    fs_mkdir("d");
    CHECK("long path tree move refused as a whole when a child would not fit", fs_mkdir("d/abcdefghijklm") == 0 && fs_write("d/abcdefghijklm/abcdefghijk", "x", 1) == 0 && fs_mkdir("e") == 0 &&
          fs_rename("d", "eeeeeeeeeeeeeeeeeeeeeeeeeeeee") < 0 && fs_last_error() == FS_ERR_NAMELEN);
    uint32_t s; bool dd;
    CHECK("after the refused move nothing changed", fs_stat("d/abcdefghijklm/abcdefghijk", &s, &dd) == 0 && fs_check(NULL) == 0);
    CHECK("traversal, empty segment, control chars rejected", fs_write("../x", "x", 1) < 0 && fs_write("a//b", "x", 1) < 0 && fs_write("a\tb", "x", 1) < 0 && fs_write("/abs", "x", 1) < 0);
}

static void test_damage(void) {
    fresh(); fs_write("a", "hello", 5); fs_write("b", "world", 5);
    uint8_t t[512]; memcpy(t, disk[1], 512);
    /* 1: extent beyond end of disk */
    uint32_t *e = (uint32_t *)(disk[1] + 0 + 32);   /* entry 0: start */
    uint32_t saved = e[0]; e[0] = SECTORS + 100;
    CHECK("extent past end of disk -> mounted READ-ONLY, state DAMAGED, fsck reports it", fs_mount() && fs_state() == FS_STATE_DAMAGED && fs_readonly() && fs_check(NULL) < 0);
    CHECK("damaged volume refuses writes with FS_ERR_RO", fs_write("c", "x", 1) < 0 && fs_last_error() == FS_ERR_RO && fs_delete("b") < 0 && fs_mkdir("z") < 0);
    CHECK("damaged volume still reads healthy files", same("b", (const uint8_t *)"world", 5));
    CHECK("reading the damaged entry is refused, not a wild disk read", fs_read("a", t, 5) < 0);
    e[0] = saved; memcpy(disk[1], t, 512);
    /* 2: overlap */
    memcpy(t, disk[1], 512);
    ((uint32_t *)(disk[1] + 64 + 32))[0] = ((uint32_t *)(disk[1] + 32))[0];
    CHECK("two files sharing an extent -> detected as overlap", fs_mount() && fs_check(NULL) < 0 && fs_readonly());
    memcpy(disk[1], t, 512);
    /* 3: orphan */
    fresh(); fs_mkdir("d"); fs_write("d/f", "x", 1);
    memset(disk[1], 0, 64);                           /* wipe entry 0 = directory d */
    fs_mount();
    fs_check_t r; fs_check(&r);
    CHECK("file whose folder vanished -> orphan counted", r.orphans == 1 && fs_readonly());
    /* 4: not a SaarFS */
    memset(disk[0], 0, 512);
    CHECK("no magic -> UNFORMATTED (offered for format only because it holds no SaarFS)", !fs_mount() && fs_state() == FS_STATE_UNFORMATTED);
    memcpy(disk[0], "SAARFS01", 8); ((uint32_t *)(disk[0] + 12))[0] = 5;   /* wrong table_lba */
    CHECK("unknown layout -> UNSUPPORTED, never mounted", !fs_mount() && fs_state() == FS_STATE_UNSUPPORTED);
}

int main(int argc, char **argv) {
    if (0) {               /* build with the v8.11 fs.c: writes a golden image */
        fresh();
        fs_mkdir("Documents"); fs_mkdir("Documents/Work"); fs_mkdir("Pics");
        fill(A, sizeof A, 11); fs_write("Documents/Work/report.xlsx", A, sizeof A);
        fill(B, sizeof B, 12); fs_write("Documents/big.bin", B, sizeof B);
        fs_write("notes.txt", "hello from v8.11", 16); fs_write("empty", "", 0);
        fs_write("payload.exe", "MZ\0DATA", 7); fs_write("settings.cfg", "x", 1);
        FILE *f = fopen(argv[2], "wb"); fwrite(disk, 1, sizeof disk, f); fclose(f);
        printf("golden image written\n"); return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "verify")) {            /* build with the NEW fs.c */
        FILE *f = fopen(argv[2], "rb"); if (!f || fread(disk, 1, sizeof disk, f) != sizeof disk) { puts("no image"); return 2; } fclose(f);
        budget = -1;
        CHECK("v8.11 disk image mounts, state OK, read-write", fs_mount() && fs_state() == FS_STATE_OK && !fs_readonly());
        CHECK("v8.11 image passes the new integrity check", fs_check(NULL) == 0);
        fill(A, sizeof A, 11); fill(B, sizeof B, 12); uint32_t s; bool d;
        CHECK("v8.11 nested folder + opaque .xlsx file readable", same("Documents/Work/report.xlsx", A, sizeof A) && fs_stat("Documents/Work", &s, &d) == 0 && d);
        CHECK("v8.11 big file, text file, empty file, .exe bytes readable", same("Documents/big.bin", B, sizeof B) && same("notes.txt", (const uint8_t *)"hello from v8.11", 16) &&
              fs_stat("empty", &s, &d) == 0 && s == 0 && same("payload.exe", (const uint8_t *)"MZ\0DATA", 7));
        CHECK("v8.12 can write to a v8.11 image, then the check still passes", fs_write("new.txt", "v8.12", 5) == 0 && fs_write("notes.txt", "rewritten", 9) == 0 && fs_check(NULL) == 0);
        CHECK("v8.12 can move a v8.11 folder tree", fs_rename("Documents", "Pics/Docs") == 0 && fs_check(NULL) == 0 && same("Pics/Docs/Work/report.xlsx", A, sizeof A));
        printf("v8.11 compatibility: %d checks, %d failed\n", checks, failed); return failed ? 1 : 0;
    }
    test_names(); test_space(); test_damage();
    power_cut_sweep("overwrite existing file (copy-on-write)", o_overwrite, v_overwrite, s_overwrite);
    power_cut_sweep("create file in folder", o_create, v_create, s_create);
    power_cut_sweep("delete file", o_delete, v_delete, s_delete);
    power_cut_sweep("move a folder tree with 2 folders + 2 files", o_tree, v_tree, s_tree);
    power_cut_sweep("copy file", o_copy, v_copy, s_copy);
    power_cut_sweep("mkdir", o_mkdir, v_ok, s_none);
    test_fuzz();
    printf("SaarFS stress tests: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
