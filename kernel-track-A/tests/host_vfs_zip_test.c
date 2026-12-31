/* Host tests: folder copy/move/delete across SaarFS + RAM disk, ZIP create/extract (STORE + DEFLATE), hostile archives.
 * Archives in tests/golden/ were made with Python's zipfile (an independent implementation). */
#include "kernel.h"
#include "system.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>

#define SECTORS 2048u
static uint8_t disk[SECTORS][512];
static int checks, failed;
bool ata_init(void) { return true; }
uint32_t ata_sectors(void) { return SECTORS; }
bool ata_read(uint32_t l, uint32_t c, void *b) { if (l > SECTORS || c > SECTORS - l) return false; memcpy(b, disk[l], (size_t)c * 512); return true; }
bool ata_write(uint32_t l, uint32_t c, const void *b) { if (l > SECTORS || c > SECTORS - l) return false; memcpy(disk[l], b, (size_t)c * 512); return true; }
void *kmalloc(size_t n) { return malloc(n); }
void kfree(void *p) { free(p); }
uint32_t heap_free_bytes(void) { return 3u << 20; }
bool keyboard_haschar(void) { return false; }
char keyboard_getchar(void) { return 0; }
void kputc(char c) { (void)c; }
int ksnprintf(char *buf, size_t n, const char *fmt, ...) { va_list ap; va_start(ap, fmt); int r = vsnprintf(buf, n, fmt, ap); va_end(ap); return r; }
#define CHECK(name, expr) do { checks++; if (expr) printf("[PASS] %s\n", name); else { printf("[FAIL] %s  (line %d, err=%d)\n", name, __LINE__, vfs_last_error()); failed++; } } while (0)

static uint8_t *slurp(const char *f, uint32_t *n) { FILE *fp = fopen(f, "rb"); if (!fp) { printf("missing fixture %s\n", f); exit(2); } fseek(fp, 0, SEEK_END); long l = ftell(fp); rewind(fp);
    uint8_t *b = malloc((size_t)l + 1); if (fread(b, 1, (size_t)l, fp) != (size_t)l) exit(2); fclose(fp); *n = (uint32_t)l; return b; }
static int put(const char *vpath, const void *d, uint32_t n) { if (vfs_wopen(vpath, n) < 0) return -1; if (vfs_wwrite(d, n) < 0) { vfs_wclose(false); return -1; } return vfs_wclose(true); }
static bool has(const char *vpath, const void *d, uint32_t n) {
    uint32_t sz; bool dir; if (vfs_stat(vpath, &sz, &dir) < 0 || dir || sz != n) return false;
    uint8_t *b = malloc(n + 1); int r = vfs_read_at(vpath, 0, b, n); bool ok = r == (int)n && !memcmp(b, d, n); free(b); return ok;
}
static bool isdir(const char *p) { bool d = false; return vfs_stat(p, NULL, &d) == 0 && d; }
static bool gone(const char *p) { return vfs_stat(p, NULL, NULL) < 0; }
static void fresh(void) { memset(disk, 0, sizeof disk); fs_format(); fs_mount(); vfs_reset(); }
static void golden(const char *name, const char *vpath) { char f[200]; snprintf(f, sizeof f, "tests/golden/%s", name); uint32_t n; uint8_t *b = slurp(f, &n); if (put(vpath, b, n) < 0) { printf("fixture load failed %s\n", name); exit(2); } free(b); }
static uint32_t rng = 99; static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

int main(void) {
    static uint8_t big[20000];
    for (uint32_t i = 0; i < sizeof big; i++) big[i] = (uint8_t)rnd();

    /* ---------- folder copy / move / delete ---------- */
    fresh();
    vfs_mkdir("proj"); vfs_mkdir("proj/src"); vfs_mkdir("proj/src/deep");
    put("proj/a.txt", "AAA", 3); put("proj/src/b.c", big, sizeof big); put("proj/src/deep/c.bin", "\0\1\2", 3);
    CHECK("recursive copy of a folder tree on the disk", vfs_copy("proj", "proj2") == 0 && isdir("proj2/src/deep") && has("proj2/a.txt", "AAA", 3) && has("proj2/src/b.c", big, sizeof big) && has("proj2/src/deep/c.bin", "\0\1\2", 3));
    CHECK("the source tree is untouched after the copy", has("proj/src/b.c", big, sizeof big) && fs_check(NULL) == 0);
    CHECK("copy onto an existing name is refused", vfs_copy("proj", "proj2") < 0 && vfs_last_error() == FS_ERR_EXIST);
    CHECK("copying a folder into itself is refused", vfs_copy("proj", "proj/src/inner") < 0 && vfs_last_error() == FS_ERR_INVAL);
    vfs_tree_t tr; CHECK("tree statistics", vfs_tree_stat("proj", &tr) == 0 && tr.files == 3 && tr.dirs == 3 && tr.bytes == sizeof big + 6);
    CHECK("move a folder tree (disk)", vfs_move("proj2", "moved") == 0 && gone("proj2") && has("moved/src/b.c", big, sizeof big) && fs_check(NULL) == 0);
    CHECK("recursive delete of a folder tree", vfs_remove_tree("moved") == 0 && gone("moved") && gone("moved/src/b.c") && fs_check(NULL) == 0);
    CHECK("copy a disk tree INTO the RAM disk", vfs_copy("proj", "ram/p") == 0 && has("ram/p/src/b.c", big, sizeof big) && isdir("ram/p/src/deep"));
    CHECK("move a RAM tree (rename with children)", vfs_move("ram/p", "ram/q") == 0 && gone("ram/p") && has("ram/q/src/deep/c.bin", "\0\1\2", 3));
    CHECK("move a RAM tree to the disk (copy, then delete the original)", vfs_move("ram/q", "fromram") == 0 && gone("ram/q") && has("fromram/src/b.c", big, sizeof big) && fs_check(NULL) == 0);
    vfs_remove_tree("fromram");
    CHECK("long paths: tree copy is refused whole when a child would not fit", vfs_mkdir("longlonglonglong") == 0 && vfs_copy("proj", "longlonglonglonglonglong") < 0 && vfs_last_error() == FS_ERR_NAMELEN && gone("longlonglonglonglonglong"));
    CHECK("copy over a >64KiB file is not truncated (disk to disk, any size)", ({ static uint8_t huge[150000]; for (uint32_t i = 0; i < sizeof huge; i++) huge[i] = (uint8_t)(i * 13);
        fs_write("huge.bin", huge, sizeof huge) == 0 && vfs_copy_file("huge.bin", "huge2.bin", false) == 0 && has("huge2.bin", huge, sizeof huge); }));
    CHECK("opening a >64KiB file for writing is refused instead of truncating it", vfs_open("huge.bin", VFS_O_RDWR) < 0 && vfs_last_error() == FS_ERR_TOOBIG);
    fs_delete("huge.bin"); fs_delete("huge2.bin");

    /* disk full during tree copy: pre-check refuses, nothing is left behind */
    fresh(); vfs_mkdir("s");
    static uint8_t blob[300000]; for (uint32_t i = 0; i < sizeof blob; i++) blob[i] = (uint8_t)rnd();
    fs_write("s/a", blob, sizeof blob); fs_write("s/b", blob, sizeof blob);
    CHECK("tree copy that cannot fit: refused up front with FS_ERR_NOSPC", vfs_copy("s", "s2") < 0 && vfs_last_error() == FS_ERR_NOSPC && gone("s2") && fs_check(NULL) == 0);
    fs_delete("s/b"); fs_write("s/b", blob, 20000); fs_write("pad", blob, sizeof blob);   /* fragment: free space exists but not in one piece */
    int rc = vfs_copy("s", "s3");
    CHECK("tree copy that fails midway removes its partial copy", rc < 0 ? (gone("s3") && fs_check(NULL) == 0) : (fs_check(NULL) == 0));

    /* ---------- ZIP: create ---------- */
    fresh();
    vfs_mkdir("docs"); vfs_mkdir("docs/sub"); put("docs/a.txt", "hello zip", 9); put("docs/sub/b.bin", big, sizeof big); put("solo.exe", "MZ\0\0DATA", 8); put("empty.dat", "", 0);
    char sel[4][32] = { "docs", "solo.exe", "empty.dat" };
    int n = zip_create((const char (*)[32])sel, 3, "pack.zip");
    CHECK("multi-file ZIP of a folder tree + files (6 entries incl. folders)", n == 6);
    uint32_t zn; uint8_t *zb; { uint32_t sz; vfs_stat("pack.zip", &sz, NULL); zb = malloc(sz); vfs_read_at("pack.zip", 0, zb, sz); zn = sz; FILE *f = fopen("build/host_pack.zip", "wb"); fwrite(zb, 1, zn, f); fclose(f); }
    CHECK("archive starts with a local header and ends with an end-of-central-directory record", zb[0] == 'P' && zb[1] == 'K' && zb[zn - 22] == 'P' && zb[zn - 21] == 'K' && zb[zn - 20] == 5);
    free(zb);
    CHECK("ZIP of a folder that contains the target archive does not include it", ({ char s2[1][32] = { "docs" }; zip_create((const char (*)[32])s2, 1, "docs/self.zip"); }) == 4 && vfs_remove_tree("docs/self.zip") == 0);
    CHECK("two selections with the same name are refused", ({ char s3[2][32] = { "docs/a.txt", "a.txt" }; put("a.txt", "x", 1); zip_create((const char (*)[32])s3, 2, "dup.zip"); }) < 0);

    /* ---------- ZIP: extract our own archive ---------- */
    uint32_t nf = 0, nd = 0;
    CHECK("extract our archive into a new folder (round trip, folders restored)", zip_extract("pack.zip", "out", &nf, &nd) == 0 && nf == 4 && nd >= 3 &&
          has("out/docs/a.txt", "hello zip", 9) && has("out/docs/sub/b.bin", big, sizeof big) && has("out/solo.exe", "MZ\0\0DATA", 8) && has("out/empty.dat", "", 0) && isdir("out/docs/sub"));
    CHECK("extracting into an existing folder name is refused", zip_extract("pack.zip", "out", NULL, NULL) < 0 && vfs_last_error() == FS_ERR_EXIST);

    /* ---------- ZIP: archives made by Python (deflate) ---------- */
    golden("deflate.zip", "d.zip");
    uint32_t tn, rn; uint8_t *tx = slurp("tests/golden/text40k.bin", &tn), *rb = slurp("tests/golden/rand3k.bin", &rn);
    CHECK("extract a DEFLATE archive made by Python zipfile", zip_extract("d.zip", "dx", &nf, &nd) == 0 && nf == 5 && has("dx/proj/readme.txt", tx, tn) && has("dx/proj/data/rand.bin", rb, rn));
    CHECK("empty file, implicit parent folders and stored folder entries", has("dx/proj/data/empty", "", 0) && has("dx/implicit/dir/file.c", "int main(void){return 0;}\n", 26) && isdir("dx/implicit/dir"));
    CHECK("a name with a space is stored with '_' (SaarFS has no spaces)", has("dx/my_notes.txt", "name has a space", 16));
    CHECK("fsck clean after all of that", fs_check(NULL) == 0);
    golden("stored.zip", "s.zip");
    CHECK("extract a STORE archive made by Python", zip_extract("s.zip", "sx", &nf, &nd) == 0 && has("sx/a.txt", "stored hello", 12) && has("sx/d/b.txt", "stored nested", 13));

    /* ---------- ZIP: hostile / broken archives: refused, nothing written ---------- */
    struct { const char *f; const char *label; int err; } bad[] = {
        { "evil.zip", "path traversal (../evil.txt)", FS_ERR_NAME }, { "abs.zip", "absolute path (/etc/passwd)", FS_ERR_NAME },
        { "long.zip", "entry name longer than SaarFS allows", FS_ERR_NAMELEN }, { "crc_bad.zip", "CRC mismatch", FS_ERR_BADARCHIVE },
        { "encrypted.zip", "encrypted entry", FS_ERR_UNSUPP }, { "truncated.zip", "truncated archive", FS_ERR_BADARCHIVE } };
    for (int i = 0; i < 6; i++) {
        char vp[24], dst[24]; snprintf(vp, sizeof vp, "b%d.zip", i); snprintf(dst, sizeof dst, "bx%d", i);
        golden(bad[i].f, vp);
        char nm[120]; snprintf(nm, sizeof nm, "refused: %s -> error %d, no folder left behind", bad[i].label, bad[i].err);
        CHECK(nm, zip_extract(vp, dst, NULL, NULL) < 0 && vfs_last_error() == bad[i].err && gone(dst) && fs_check(NULL) == 0);
    }
    CHECK("a file that is not a ZIP at all", put("junk.zip", big, 5000) == 0 && zip_extract("junk.zip", "jx", NULL, NULL) < 0 && gone("jx"));
    /* fuzz: flip bytes in the DEFLATE archive; must never crash, hang or leave a half-extracted folder */
    uint32_t dz; uint8_t *orig = slurp("tests/golden/deflate.zip", &dz); int survived = 0, ok_or_clean = 0;
    for (int it = 0; it < 400; it++) {
        uint8_t *m = malloc(dz); memcpy(m, orig, dz);
        for (int k = 0; k < 1 + (int)(rnd() % 4); k++) m[rnd() % dz] ^= (uint8_t)(1u << (rnd() % 8));
        put("fz.zip", m, dz); free(m);
        int r = zip_extract("fz.zip", "fzx", NULL, NULL); survived++;
        if (r < 0 ? gone("fzx") : isdir("fzx")) ok_or_clean++;
        if (!gone("fzx")) vfs_remove_tree("fzx");
        if (fs_check(NULL) != 0) break;
    }
    CHECK("400 corrupted archives: no crash/hang, failures leave nothing behind, fsck always clean", survived == 400 && ok_or_clean == 400 && fs_check(NULL) == 0);

    /* ZIP onto a nearly full disk: refused up front, no archive left, fsck clean */
    fresh(); { static uint8_t fb[300000]; for (uint32_t i = 0; i < sizeof fb; i++) fb[i] = (uint8_t)rnd();
        fs_write("f1", fb, sizeof fb); fs_write("f2", fb, sizeof fb); fs_write("f3", fb, sizeof fb); fs_write("f4", fb, 100000);
        char s6[1][32] = { "f1" };
        CHECK("ZIP that cannot fit on the disk: NOSPC, no partial archive, fsck clean", zip_create((const char (*)[32])s6, 1, "full.zip") < 0 && vfs_last_error() == FS_ERR_NOSPC && gone("full.zip") && fs_check(NULL) == 0); }
    /* RAM destination and RAM limit */
    fresh(); vfs_mkdir("ram/z");
    CHECK("extract into the RAM disk", ({ golden("stored.zip", "s.zip"); zip_extract("s.zip", "ram/zx", NULL, NULL); }) == 0 && has("ram/zx/a.txt", "stored hello", 12));
    CHECK("ZIP target on the RAM disk bigger than the RAM file limit is refused", ({ fs_write("big.bin", blob, sizeof blob); char s5[1][32] = { "big.bin" }; zip_create((const char (*)[32])s5, 1, "ram/big.zip"); }) < 0 && vfs_last_error() == FS_ERR_TOOBIG);
    vfs_reset();
    printf("Host VFS/ZIP tests: %d checks, %d failed\n", checks, failed);
    free(tx); free(rb); free(orig);
    return failed ? 1 : 0;
}
