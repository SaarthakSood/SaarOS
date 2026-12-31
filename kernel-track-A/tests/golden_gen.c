/* Generates tests/golden/saarfs_v8_11.img using the UNMODIFIED v8.11 fs.c (build it against the v8.11 sources:
 *   gcc -I<v8.11>/include tests/golden_gen.c <v8.11>/src/fs.c -o gen && ./gen tests/golden/saarfs_v8_11.img ). */
#include "kernel.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define SECTORS 512u
static uint8_t disk[SECTORS][512];
bool ata_init(void) { return true; }
uint32_t ata_sectors(void) { return SECTORS; }
bool ata_read(uint32_t l, uint32_t c, void *b) { if (l > SECTORS || c > SECTORS - l) return false; memcpy(b, disk[l], (size_t)c * 512); return true; }
bool ata_write(uint32_t l, uint32_t c, const void *b) { if (l > SECTORS || c > SECTORS - l) return false; memcpy(disk[l], b, (size_t)c * 512); return true; }
static void fill(uint8_t *b, uint32_t n, uint8_t seed) { for (uint32_t i = 0; i < n; i++) b[i] = (uint8_t)(seed * 31 + i * 7); }
int main(int argc, char **argv) {
    static uint8_t A[3000], B[9000];
    if (argc < 2) return 2;
    fs_format(); fs_mount();
    fs_mkdir("Documents"); fs_mkdir("Documents/Work"); fs_mkdir("Pics");
    fill(A, sizeof A, 11); fs_write("Documents/Work/report.xlsx", A, sizeof A);
    fill(B, sizeof B, 12); fs_write("Documents/big.bin", B, sizeof B);
    fs_write("notes.txt", "hello from v8.11", 16); fs_write("empty", "", 0);
    fs_write("payload.exe", "MZ\0DATA", 7); fs_write("settings.cfg", "x", 1);
    FILE *f = fopen(argv[1], "wb"); fwrite(disk, 1, sizeof disk, f); fclose(f);
    puts("golden v8.11 image written"); return 0;
}
