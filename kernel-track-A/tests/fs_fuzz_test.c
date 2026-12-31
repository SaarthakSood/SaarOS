/* Corrupt-disk fuzz of SaarFS (src/fs.c) on a memory disk, under ASan/UBSan:
 *   gcc -Wall -Wextra -DHOSTED -Iinclude -fsanitize=address,undefined -o /tmp/fsfuzz tests/fs_fuzz_test.c src/fs.c && /tmp/fsfuzz
 * Checks: no crash, no hang (every operation does a bounded number of sector reads), reads never return more than asked,
 * and a volume that mounts read-only (damaged table) never changes a single byte of the disk. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include "kernel.h"
#include "system.h"

#define SECTORS 512u
static uint8_t disk[SECTORS * 512], pristine[SECTORS * 512];
static uint32_t reads, read_limit; static bool runaway;
uint32_t ata_sectors(void) { return SECTORS; }
bool ata_read(uint32_t lba, uint32_t n, void *buf) {
    if ((uint64_t)lba + n > SECTORS) return false;
    if (++reads > read_limit) { runaway = true; return false; }
    memcpy(buf, disk + (size_t)lba * 512, (size_t)n * 512); return true;
}
bool ata_write(uint32_t lba, uint32_t n, const void *buf) {
    if ((uint64_t)lba + n > SECTORS) return false;
    memcpy(disk + (size_t)lba * 512, buf, (size_t)n * 512); return true;
}
static uint32_t seed = 0x5AA2F5u;
static uint32_t rnd(void) { seed = seed * 1664525u + 1013904223u; return seed >> 8; }
static uint64_t sum(void) { uint64_t h = 1469598103934665603ull; for (size_t i = 0; i < sizeof disk; i++) h = (h ^ disk[i]) * 1099511628211ull; return h; }

static int fails;
static void build(void) {
    read_limit = 0xFFFFFFFFu;
    memset(disk, 0, sizeof disk);
    if (!fs_format() || !fs_mount()) { puts("[FAIL] format"); exit(1); }
    char data[3000]; for (unsigned i = 0; i < sizeof data; i++) data[i] = (char)('a' + i % 26);
    fs_mkdir("docs"); fs_mkdir("docs/sub");
    fs_write("a.txt", "hello", 5); fs_write("docs/b.txt", data, 3000); fs_write("docs/sub/c.bin", data, 1200); fs_write("big.bin", data, 3000);
    memcpy(pristine, disk, sizeof disk);
}
static void exercise(int it) {
    char name[32], buf[4096]; uint32_t size; bool is_dir; int n;
    for (int i = 0; i < 70; i++) if (fs_list(i, name, &size) != 0) break;
    for (int i = 0; i < 70; i++) if (fs_readdir("", i, name, &size, &is_dir) != 0) break;
    for (int i = 0; i < 70; i++) if (fs_readdir("docs", i, name, &size, &is_dir) != 0) break;
    n = fs_read("a.txt", buf, 64); if (n > 64) { printf("[FAIL] read returned %d > 64 (it %d)\n", n, it); fails++; }
    n = fs_read("docs/b.txt", buf, 4096); if (n > 4096) { printf("[FAIL] read returned %d > 4096 (it %d)\n", n, it); fails++; }
    n = fs_read("big.bin", buf, 10); if (n > 10) { printf("[FAIL] read returned %d > 10 (it %d)\n", n, it); fails++; }
    fs_stat("docs/sub/c.bin", &size, &is_dir); fs_stat("../x", &size, &is_dir); fs_free_sectors(); fs_largest_free();
    uint64_t before = sum(); bool ro = fs_readonly() || fs_state() != FS_STATE_OK;
    fs_write("new.txt", "x", 1); fs_mkdir("newdir"); fs_delete("a.txt"); fs_rename("big.bin", "big2.bin"); fs_rmdir("docs/sub"); fs_write("docs/b.txt", buf, 2500);
    if (ro && sum() != before) { printf("[FAIL] read-only / damaged volume was modified (it %d)\n", it); fails++; }
}
int main(void) {
    build(); int mounted = 0, readonly = 0;
    for (int it = 0; it < 20000; it++) {
        memcpy(disk, pristine, sizeof disk);
        int flips = 1 + it % 6;
        for (int f = 0; f < flips; f++) {
            uint32_t r = rnd() % 10, off;
            if (r < 5) off = rnd() % 512;                       /* superblock */
            else if (r < 9) off = 512 + rnd() % (8 * 512);      /* file table */
            else off = (9 + rnd() % 30) * 512 + rnd() % 512;    /* start of the data area */
            disk[off] = (uint8_t)rnd();
        }
        reads = 0; read_limit = 5000; runaway = false;
        if (fs_mount()) { mounted++; if (fs_readonly()) readonly++; exercise(it); }
        if (runaway) { printf("[FAIL] runaway reads at iteration %d\n", it); fails++; break; }
    }
    printf("[%s] 20000 corrupted disks: no crash, no hang (%d mounted, %d of them read-only)\n", fails ? "FAIL" : "PASS", mounted, readonly);
    printf("fs fuzz test: %d failure(s)\n", fails); return fails ? 1 : 0;
}
