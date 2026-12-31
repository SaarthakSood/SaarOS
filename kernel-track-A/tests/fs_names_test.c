/* SaarFS names, overwrite and delete on a memory disk (found by the external stress test: a 33-char name is rejected, 31 is the limit).
 *   gcc -Wall -Wextra -DHOSTED -Iinclude -fsanitize=address,undefined -o /tmp/fsnames tests/fs_names_test.c src/fs.c && /tmp/fsnames */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include "kernel.h"
#include "system.h"
#define SECTORS 512u
static uint8_t disk[SECTORS * 512];
uint32_t ata_sectors(void) { return SECTORS; }
bool ata_read(uint32_t lba, uint32_t n, void *buf) { if ((uint64_t)lba + n > SECTORS) return false; memcpy(buf, disk + (size_t)lba * 512, (size_t)n * 512); return true; }
bool ata_write(uint32_t lba, uint32_t n, const void *buf) { if ((uint64_t)lba + n > SECTORS) return false; memcpy(disk + (size_t)lba * 512, buf, (size_t)n * 512); return true; }
static int fails;
#define CHECK(c, m) do { if (c) printf("PASS %s\n", m); else { printf("FAIL %s\n", m); fails++; } } while (0)
static void name_of_len(char *dst, int len) { for (int i = 0; i < len; i++) dst[i] = (char)('A' + i % 26); dst[len - 4] = '.'; dst[len - 3] = 'T'; dst[len - 2] = 'X'; dst[len - 1] = 'T'; dst[len] = 0; }
int main(void) {
    memset(disk, 0, sizeof disk); if (!fs_format() || !fs_mount()) { puts("FAIL format"); return 1; }
    char n31[40], n32[40], n33[40], n69[80]; name_of_len(n31, 31); name_of_len(n32, 32); name_of_len(n33, 33); name_of_len(n69, 69);
    CHECK(fs_write(n31, "x", 1) == 0, "31-char name accepted (the limit)");
    CHECK(fs_write(n32, "x", 1) != 0, "32-char name rejected");
    CHECK(fs_write(n33, "x", 1) != 0, "33-char name rejected (the stress test's sentinel name)");
    CHECK(fs_write(n69, "x", 1) != 0, "69-char name rejected");
    CHECK(fs_write("../etc/passwd", "x", 1) != 0 && fs_write("a/../b", "x", 1) != 0, "path traversal rejected");
    CHECK(fs_write("SENTINEL.TXT", "one", 3) == 0, "create a short-named sentinel");
    CHECK(fs_write("SENTINEL.TXT", "second!", 7) == 0, "overwrite existing file");
    char b[16] = {0}; int r = fs_read("SENTINEL.TXT", b, sizeof b - 1);
    CHECK(r == 7 && !memcmp(b, "second!", 7), "read-back shows the overwritten content exactly");
    CHECK(fs_delete("SENTINEL.TXT") == 0, "delete the sentinel");
    uint32_t sz; bool d;
    CHECK(fs_stat("SENTINEL.TXT", &sz, &d) != 0, "deleted file is gone");
    CHECK(fs_delete("SENTINEL.TXT") != 0, "deleting it twice fails cleanly");
    fs_check_t c; fs_check(&c); CHECK(c.errors == 0, "filesystem consistent after all of the above");
    printf("fs names test: %d failure(s)\n", fails); return fails != 0;
}
