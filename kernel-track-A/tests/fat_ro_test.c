/* Host test for src/fat_ro.c: gcc -Wall -Wextra -fsanitize=address,undefined -Iinclude -o /tmp/fatt tests/fat_ro_test.c src/fat_ro.c && /tmp/fatt */
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "fat_ro.h"

#define SECTOR 512U
#define PART_LBA 7U
#define FAT16_CLUSTERS 4085U
#define FAT32_CLUSTERS 65525U
#define FAT16_SECTORS 16U
#define FAT32_SECTORS 512U
#define FAT16_TOTAL (1U + 2U * FAT16_SECTORS + 1U + FAT16_CLUSTERS)
#define FAT32_TOTAL (1U + 2U * FAT32_SECTORS + FAT32_CLUSTERS)

typedef struct { uint8_t *data; uint32_t sectors, reads, writes, read_limit; bool runaway; } memdisk_t;

static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static uint32_t fat_data_start(bool fat32) { return fat32 ? 1U + 2U * FAT32_SECTORS : 1U + 2U * FAT16_SECTORS + 1U; }

static bool mem_read(void *ctx, uint32_t lba, uint32_t count, void *buf) {
    memdisk_t *disk = ctx;
    if (!disk || !buf || count == 0 || lba < PART_LBA) return false;
    uint32_t rel = lba - PART_LBA;
    if (rel >= disk->sectors || count > disk->sectors - rel) return false;
    if (disk->read_limit && ++disk->reads > disk->read_limit) { disk->runaway = true; return false; }   /* hang guard for the fuzz test */
    if (!disk->read_limit) disk->reads++;
    memcpy(buf, disk->data + (size_t)rel * SECTOR, (size_t)count * SECTOR);
    return true;
}
static uint8_t *sector_ptr(memdisk_t *d, uint32_t lba) { return (!d || lba >= d->sectors) ? NULL : d->data + (size_t)lba * SECTOR; }

static void set_fat(memdisk_t *disk, bool fat32, uint32_t cluster, uint32_t value) {
    uint32_t fat_sectors = fat32 ? FAT32_SECTORS : FAT16_SECTORS, es = fat32 ? 4U : 2U, bo = cluster * es;
    for (uint32_t copy = 0; copy < 2; copy++) {
        uint8_t *p = sector_ptr(disk, 1 + copy * fat_sectors + bo / SECTOR);
        if (!p) continue;
        if (fat32) put32(p + bo % SECTOR, value); else put16(p + bo % SECTOR, (uint16_t)value);
    }
}
static uint32_t cluster_lba(bool fat32, uint32_t cluster) { return fat_data_start(fat32) + cluster - 2U; }
static void set_dirent(uint8_t *p, const char name[11], uint8_t attr, uint32_t cluster, uint32_t size, bool fat32) {
    memset(p, 0, 32); memcpy(p, name, 11); p[11] = attr;
    put16(p + 20, fat32 ? (uint16_t)(cluster >> 16) : 0); put16(p + 26, (uint16_t)cluster); put32(p + 28, size);
}
static uint8_t lfn_checksum(const uint8_t *s) { uint8_t sum = 0; for (unsigned i = 0; i < 11; i++) sum = (uint8_t)(((sum & 1U) ? 0x80U : 0U) + (sum >> 1) + s[i]); return sum; }
static void make_lfn(uint8_t *p, const char *name, unsigned ordinal, unsigned total, const uint8_t *short_entry) {
    static const uint8_t positions[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
    uint16_t units[26]; for (unsigned i = 0; i < 26; i++) units[i] = 0xFFFFU;
    unsigned length = (unsigned)strlen(name);
    for (unsigned i = 0; i < length && i < 26; i++) units[i] = (uint8_t)name[i];
    if (length < 26) units[length] = 0;
    memset(p, 0xFF, 32); p[0] = (uint8_t)ordinal; if (ordinal == total) p[0] |= 0x40U;
    p[11] = 0x0F; p[12] = 0; p[13] = lfn_checksum(short_entry); put16(p + 26, 0);
    unsigned base = (ordinal - 1U) * 13U;
    for (unsigned i = 0; i < 13; i++) put16(p + positions[i], units[base + i]);
}
static void fill_cluster(memdisk_t *disk, bool fat32, uint32_t cluster, const uint8_t *data, uint32_t length) {
    uint8_t *p = sector_ptr(disk, cluster_lba(fat32, cluster)); if (!p) return;
    memset(p, 0, SECTOR); if (length > SECTOR) length = SECTOR; memcpy(p, data, length);
}
static void fill_numbered_cluster(memdisk_t *disk, bool fat32, uint32_t cluster, uint32_t logical_offset) {
    uint8_t *p = sector_ptr(disk, cluster_lba(fat32, cluster)); if (!p) return;
    for (uint32_t i = 0; i < SECTOR; i++) p[i] = (uint8_t)('A' + ((logical_offset + i) % 26U));
}

static bool build_image(memdisk_t *disk, bool fat32) {
    uint32_t total = fat32 ? FAT32_TOTAL : FAT16_TOTAL, fat_size = fat32 ? FAT32_SECTORS : FAT16_SECTORS;
    disk->data = calloc(total, SECTOR); if (!disk->data) return false;
    disk->sectors = total; disk->reads = 0; disk->writes = 0; disk->read_limit = 0; disk->runaway = false;
    uint8_t *boot = sector_ptr(disk, 0);
    boot[0] = 0xEB; boot[1] = 0x58; boot[2] = 0x90; memcpy(boot + 3, "SAAROS  ", 8);
    put16(boot + 11, 512); boot[13] = 1; put16(boot + 14, 1); boot[16] = 2;
    if (fat32) { put16(boot + 17, 0); put16(boot + 19, 0); put16(boot + 22, 0); put32(boot + 32, total); put32(boot + 36, fat_size); put16(boot + 42, 0); put32(boot + 44, 2); }
    else { put16(boot + 17, 16); put16(boot + 19, (uint16_t)total); put16(boot + 22, (uint16_t)fat_size); }
    boot[510] = 0x55; boot[511] = 0xAA;
    if (fat32) { set_fat(disk, true, 0, 0x0FFFFFF8); set_fat(disk, true, 1, 0x0FFFFFFF); } else { set_fat(disk, false, 0, 0xFFF8); set_fat(disk, false, 1, 0xFFFF); }
    uint32_t dir_cluster = fat32 ? 3U : 6U, one_cluster = fat32 ? 4U : 2U, three_first = fat32 ? 5U : 3U, three_second = three_first + 1U, three_third = three_first + 2U, long_cluster = fat32 ? 8U : 7U;
    uint32_t eoc = fat32 ? 0x0FFFFFFFU : 0xFFFFU;
    set_fat(disk, fat32, dir_cluster, eoc); set_fat(disk, fat32, one_cluster, eoc);
    set_fat(disk, fat32, three_first, three_second); set_fat(disk, fat32, three_second, three_third); set_fat(disk, fat32, three_third, eoc);
    set_fat(disk, fat32, long_cluster, eoc); if (fat32) set_fat(disk, true, 2, eoc);
    uint8_t *root = fat32 ? sector_ptr(disk, cluster_lba(true, 2)) : sector_ptr(disk, 1 + 2 * FAT16_SECTORS);
    if (!root) return false;
    set_dirent(root, "DIR        ", FAT_ATTR_DIRECTORY, dir_cluster, 0, fat32);
    set_dirent(root + 32, "CAF\xc9 \x80  TXT", FAT_ATTR_ARCHIVE, one_cluster, 12, fat32);    /* non-ASCII bytes in an 8.3 name */
    uint8_t *directory = sector_ptr(disk, cluster_lba(fat32, dir_cluster)); if (!directory) return false;
    set_dirent(directory, "ONE     TXT", FAT_ATTR_ARCHIVE, one_cluster, 12, fat32);
    set_dirent(directory + 32, "THREE   BIN", FAT_ATTR_ARCHIVE, three_first, 1300, fat32);
    set_dirent(directory + 64, "LONGFI~1TXT", FAT_ATTR_ARCHIVE, long_cluster, 4, fat32);
    uint8_t short_entry[32]; memcpy(short_entry, directory + 64, 32);
    make_lfn(directory + 64, "Long File Name.txt", 2, 2, short_entry);
    make_lfn(directory + 96, "Long File Name.txt", 1, 2, short_entry);
    memcpy(directory + 128, short_entry, 32);
    fill_cluster(disk, fat32, one_cluster, (const uint8_t *)"hello saaros", 12);
    fill_numbered_cluster(disk, fat32, three_first, 0); fill_numbered_cluster(disk, fat32, three_second, 512); fill_numbered_cluster(disk, fat32, three_third, 1024);
    fill_cluster(disk, fat32, long_cluster, (const uint8_t *)"LONG", 4);
    return true;
}

static int failures;
static void check(bool c, const char *name) { if (c) printf("[PASS] %s\n", name); else { printf("[FAIL] %s\n", name); failures++; } }
static bool numbered_ok(const uint8_t *b, uint32_t start, int n) { for (int i = 0; i < n; i++) if (b[i] != (uint8_t)('A' + ((start + (uint32_t)i) % 26))) return false; return true; }

static void run_filesystem_tests(bool fat32) {
    memdisk_t disk = {0}; fat_vol_t volume; const char *tag = fat32 ? "FAT32 " : "FAT16 "; char nm[96];
    if (!build_image(&disk, fat32)) { printf("[FAIL] Image allocation\n"); failures++; return; }
    int rc = fat_mount(&volume, mem_read, &disk, PART_LBA);
    check(rc == FAT_OK, fat32 ? "FAT32 mount" : "FAT16 mount");
    if (rc != FAT_OK) { free(disk.data); return; }
    check(volume.fat_type == (fat32 ? FAT_TYPE_32 : FAT_TYPE_16), "Correct FAT type detection");
    fat_ent_t entry;
    rc = fat_readdir(&volume, "", 0, &entry); check(rc == 0 && entry.is_dir && strcmp(entry.name, "DIR") == 0, "Root directory listing");
    rc = fat_readdir(&volume, "", 1, &entry); check(rc == 0 && strcmp(entry.name, "CAF?.TXT") == 0, "Non-ASCII 8.3 byte becomes '?'");
    rc = fat_readdir(&volume, "DIR", 0, &entry); check(rc == 0 && strcmp(entry.name, "ONE.TXT") == 0, "Short filename listing");
    rc = fat_readdir(&volume, "DIR", 1, &entry); check(rc == 0 && strcmp(entry.name, "THREE.BIN") == 0, "Three-cluster filename listing");
    rc = fat_readdir(&volume, "DIR", 2, &entry); check(rc == 0 && strcmp(entry.name, "Long File Name.txt") == 0, "Long filename listing");
    rc = fat_readdir(&volume, "DIR", 3, &entry); check(rc == -1, "Directory end detection");
    rc = fat_stat(&volume, "dir/one.txt", &entry); check(rc == FAT_OK && entry.size == 12 && !entry.is_dir, "Case-insensitive stat");
    rc = fat_stat(&volume, "DIR/Long File Name.txt", &entry); check(rc == FAT_OK && entry.size == 4, "LFN stat");
    rc = fat_stat(&volume, "DIR/../DIR/ONE.TXT", &entry); check(rc == FAT_E_PATH, "Parent traversal rejected");
    rc = fat_stat(&volume, "DIR/NOPE.TXT", &entry); check(rc == FAT_E_NOT_FOUND, "Missing file reported");
    rc = fat_stat(&volume, "DIR/ONE.TXT/X", &entry); check(rc == FAT_E_NOT_DIR, "File used as directory rejected");
    uint8_t buf[2048]; memset(buf, 0, sizeof buf);
    rc = fat_read(&volume, "DIR/ONE.TXT", 0, buf, 64); check(rc == 12 && !memcmp(buf, "hello saaros", 12), "Read single-cluster file");
    memset(buf, 0, 64); rc = fat_read(&volume, "DIR/Long File Name.txt", 0, buf, 64); check(rc == 4 && !memcmp(buf, "LONG", 4), "Read LFN file");
    rc = fat_read(&volume, "DIR/THREE.BIN", 500, buf, 40); check(rc == 40 && numbered_ok(buf, 500, 40), "Read across cluster boundary");
    rc = fat_read(&volume, "DIR/THREE.BIN", 600, buf, 64); check(rc == 64 && numbered_ok(buf, 600, 64), "Read from middle of cluster");
    rc = fat_read(&volume, "DIR/THREE.BIN", 1000, buf, 64); check(rc == 64 && numbered_ok(buf, 1000, 64), "Read across second cluster boundary");
    rc = fat_read(&volume, "DIR/THREE.BIN", 0, buf, 2048); check(rc == 1300 && numbered_ok(buf, 0, 1300), "Read whole file (size clamps the read)");
    rc = fat_read(&volume, "DIR/ONE.TXT", 100, buf, 64); check(rc == 0, "Read beyond EOF");
    /* sequential reads in odd-sized chunks must give the same bytes as one big read (exercises the chain position cache) */
    { bool ok = true; uint8_t all[1300]; uint32_t off = 0; while (off < 1300) { int n = fat_read(&volume, "DIR/THREE.BIN", off, all + off, 77); if (n <= 0) { ok = false; break; } off += (uint32_t)n; }
      snprintf(nm, sizeof nm, "%ssequential 77-byte chunks equal the file", tag); check(ok && off == 1300 && numbered_ok(all, 0, 1300), nm); }
    { bool ok = true; for (int back = 0; back < 3; back++) { uint32_t o = (uint32_t)(1200 - back * 500); int n = fat_read(&volume, "DIR/THREE.BIN", o, buf, 50); if (n != 50 || !numbered_ok(buf, o, 50)) ok = false; }
      check(ok, "Reading backwards (cache must not be used past the offset)"); }
    check(disk.writes == 0, "No block writes");
    free(disk.data);
}

static void corrupt_test(bool fat32, int corruption) {
    memdisk_t disk = {0}; fat_vol_t volume;
    if (!build_image(&disk, fat32)) { failures++; return; }
    uint32_t first = fat32 ? 5U : 3U, second = first + 1U;
    if (corruption == 0) { set_fat(&disk, fat32, first, second); set_fat(&disk, fat32, second, first); }
    else if (corruption == 1) set_fat(&disk, fat32, first, fat32 ? 0x0FFFFFF0U : 0xFFF0U);
    else put16(sector_ptr(&disk, 0) + 11, 1024);
    int rc = fat_mount(&volume, mem_read, &disk, PART_LBA);
    if (corruption == 2) check(rc == FAT_E_BPB, "Corrupt BPB rejected");
    else if (rc == FAT_OK) { uint8_t buf[1300]; rc = fat_read(&volume, "DIR/THREE.BIN", 0, buf, sizeof buf); check(rc == FAT_E_CHAIN, corruption == 0 ? "Looping chain rejected" : "Invalid FAT value rejected"); }
    else check(false, "Corrupt chain test mount");
    free(disk.data);
}

/* a 'real size' FAT32 volume: 70000 clusters of 2 sectors, files at the far end of the FAT */
#define BIG_CL 70000U
#define BIG_SPC 2U
#define BIG_FAT 560U
#define BIG_TOTAL (1U + 2U * BIG_FAT + BIG_CL * BIG_SPC)
static uint32_t big_lba(uint32_t c) { return 1U + 2U * BIG_FAT + (c - 2U) * BIG_SPC; }
static void big_fat(memdisk_t *d, uint32_t c, uint32_t v) { for (uint32_t k = 0; k < 2; k++) put32(sector_ptr(d, 1 + k * BIG_FAT + c * 4 / SECTOR) + c * 4 % SECTOR, v); }
static void run_big_fat32(void) {
    memdisk_t disk = {0}; fat_vol_t vol;
    disk.data = calloc(BIG_TOTAL, SECTOR); disk.sectors = BIG_TOTAL;
    if (!disk.data) { printf("[FAIL] big image allocation\n"); failures++; return; }
    uint8_t *boot = sector_ptr(&disk, 0);
    put16(boot + 11, 512); boot[13] = BIG_SPC; put16(boot + 14, 1); boot[16] = 2; put32(boot + 32, BIG_TOTAL); put32(boot + 36, BIG_FAT); put32(boot + 44, 2); boot[510] = 0x55; boot[511] = 0xAA;
    big_fat(&disk, 0, 0x0FFFFFF8); big_fat(&disk, 1, 0x0FFFFFFF); big_fat(&disk, 2, 0x0FFFFFFF);
    big_fat(&disk, 50000, 60000); big_fat(&disk, 60000, 69999); big_fat(&disk, 69999, 0x0FFFFFFF);
    set_dirent(sector_ptr(&disk, big_lba(2)), "BIG     BIN", FAT_ATTR_ARCHIVE, 50000, 3000, true);
    int ok = 1; uint32_t chain[3] = { 50000, 60000, 69999 };
    for (int c = 0; c < 3; c++) for (uint32_t s = 0; s < BIG_SPC; s++) { uint8_t *p = sector_ptr(&disk, big_lba(chain[c]) + s); for (uint32_t i = 0; i < SECTOR; i++) p[i] = (uint8_t)((c * 1024 + s * 512 + i) * 7 + 3); }
    int rc = fat_mount(&vol, mem_read, &disk, PART_LBA);
    check(rc == FAT_OK && vol.fat_type == FAT_TYPE_32 && vol.cluster_count == BIG_CL, "FAT32 with 70000 clusters mounts (the draft rejected everything above 65525)");
    if (rc == FAT_OK) {
        static uint8_t buf[3200]; rc = fat_read(&vol, "BIG.BIN", 0, buf, sizeof buf);
        for (int i = 0; i < 3000 && rc == 3000; i++) if (buf[i] != (uint8_t)(i * 7 + 3)) ok = 0;
        check(rc == 3000 && ok, "File whose chain spans the far end of a big FAT");
        rc = fat_read(&vol, "BIG.BIN", 2500, buf, 100); ok = 1; for (int i = 0; i < 100 && rc == 100; i++) if (buf[i] != (uint8_t)((2500 + i) * 7 + 3)) ok = 0;
        check(rc == 100 && ok, "Read near the end of a big file");
    }
    free(disk.data);
}

/* random corruption of the boot sector, FAT and directories: must never crash, hang or read outside the image (run under ASan/UBSan) */
static void run_fuzz(bool fat32) {
    memdisk_t disk = {0}; fat_vol_t vol; uint32_t seed = fat32 ? 0xC0FFEEu : 0xBEEF01u; int mounted = 0;
    if (!build_image(&disk, fat32)) { failures++; return; }
    uint32_t dir_lba = cluster_lba(fat32, fat32 ? 3 : 6), root_lba = fat32 ? cluster_lba(true, 2) : 1 + 2 * FAT16_SECTORS;
    uint32_t regions[4] = { 0, 1, dir_lba, root_lba }; uint32_t span[4] = { 96, 64, 200, 96 };
    for (int it = 0; it < 30000; it++) {
        struct { uint32_t off; uint8_t old; } undo[6]; int nu = 0;
        int flips = 1 + it % 5;
        for (int f = 0; f < flips; f++) {
            seed = seed * 1664525u + 1013904223u; int r = (int)((seed >> 12) % 4); seed = seed * 1664525u + 1013904223u;
            uint32_t off = regions[r] * SECTOR + (seed >> 8) % span[r]; undo[nu].off = off; undo[nu].old = disk.data[off]; nu++;
            seed = seed * 1664525u + 1013904223u; disk.data[off] = (uint8_t)(seed >> 11);
        }
        disk.reads = 0; disk.read_limit = 200000; disk.runaway = false;
        if (fat_mount(&vol, mem_read, &disk, PART_LBA) == FAT_OK) {
            mounted++; fat_ent_t e; uint8_t b[1400];
            for (int i = 0; i < 6; i++) fat_readdir(&vol, "", i, &e);
            for (int i = 0; i < 6; i++) fat_readdir(&vol, "DIR", i, &e);
            fat_stat(&vol, "DIR/THREE.BIN", &e); fat_read(&vol, "DIR/THREE.BIN", (uint32_t)(it % 700), b, sizeof b); fat_read(&vol, "DIR/Long File Name.txt", 0, b, 8);
        }
        if (disk.runaway) { printf("[FAIL] fuzz: runaway reads at iteration %d\n", it); failures++; break; }
        while (nu--) disk.data[undo[nu].off] = undo[nu].old;
    }
    printf("[PASS] %s fuzz: 30000 corrupted volumes, no crash or runaway (%d still mounted)\n", fat32 ? "FAT32" : "FAT16", mounted);
    free(disk.data);
}

int main(void) {
    printf("[INFO] FAT16 tests\n"); run_filesystem_tests(false);
    printf("[INFO] FAT32 tests\n"); run_filesystem_tests(true);
    printf("[INFO] Corrupt filesystem tests\n");
    corrupt_test(false, 0); corrupt_test(false, 1); corrupt_test(false, 2); corrupt_test(true, 0); corrupt_test(true, 1); corrupt_test(true, 2);
    printf("[INFO] Large FAT32\n"); run_big_fat32();
    printf("[INFO] Fuzz\n"); run_fuzz(false); run_fuzz(true);
    printf("fat ro test: %d failure(s)\n", failures);
    return failures ? 1 : 0;
}
