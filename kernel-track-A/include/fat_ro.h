#ifndef SAAROS_FAT_RO_H
#define SAAROS_FAT_RO_H
/* Read-only FAT16/FAT32 driver over a block callback (drafted by Gemini/Grok, reviewed and fixed). It never writes. Not wired into the VFS yet. */
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define FAT_SECTOR_SIZE 512U
#define FAT_MAX_NAME 64U
#define FAT_CACHE_SIZE 512U
#define FAT_MAX_PATH 256U

#define FAT_TYPE_16 16U
#define FAT_TYPE_32 32U

#define FAT_ATTR_READ_ONLY 0x01U
#define FAT_ATTR_HIDDEN    0x02U
#define FAT_ATTR_SYSTEM    0x04U
#define FAT_ATTR_VOLUME    0x08U
#define FAT_ATTR_DIRECTORY 0x10U
#define FAT_ATTR_ARCHIVE   0x20U
#define FAT_ATTR_LFN       0x0FU

typedef bool (*fat_read_fn)(void *ctx, uint32_t lba, uint32_t count, void *buf);   /* 512-byte sectors, absolute LBA */

typedef struct fat_vol {
    fat_read_fn read; void *ctx;
    uint32_t part_lba, total_sectors, fat_lba, fat_sectors, data_lba, root_dir_lba, root_dir_sectors, root_cluster;
    uint32_t cluster_count, max_cluster;
    uint16_t root_entries, reserved_sectors;
    uint8_t sectors_per_cluster, fat_count, fat_type, mounted;
    uint32_t cache_lba; uint8_t cache_valid; uint8_t cache[FAT_CACHE_SIZE];          /* one-sector cache */
    uint16_t lfn_units[260]; uint8_t lfn_checksum, lfn_valid, lfn_expected, lfn_total;   /* LFN decoding workspace */
    uint32_t fwalk_start, fwalk_idx, fwalk_cluster; uint8_t fwalk_valid;               /* remembers where the last fat_read stopped in a chain (read-only volume, so always valid) */
} fat_vol_t;

typedef struct { char name[FAT_MAX_NAME]; uint32_t size; uint32_t cluster; bool is_dir; } fat_ent_t;

enum {
    FAT_OK = 0, FAT_E_ARGUMENT = -1, FAT_E_IO = -2, FAT_E_BPB = -3, FAT_E_UNSUPPORTED = -4, FAT_E_RANGE = -5, FAT_E_CLUSTER = -6,
    FAT_E_CHAIN = -7, FAT_E_NOT_DIR = -8, FAT_E_NOT_FOUND = -9, FAT_E_CORRUPT = -10, FAT_E_PATH = -11
};

int fat_mount(fat_vol_t *v, fat_read_fn rd, void *ctx, uint32_t part_lba);
int fat_readdir(fat_vol_t *v, const char *path, int idx, fat_ent_t *out);   /* 0 = entry, -1 = end of directory or error (same convention as host_ro_readdir) */
int fat_stat(fat_vol_t *v, const char *path, fat_ent_t *out);
int fat_read(fat_vol_t *v, const char *path, uint32_t off, void *buf, uint32_t max);   /* bytes read, or a negative FAT_E_* */
const char *fat_strerror(int error);
#endif
