#include "kernel.h"
#include "system.h"
#include "fat_ro.h"

/* Track A read-only disks. Finds FAT16/FAT32 volumes on the SATA (AHCI) and NVMe disks (whole-disk FAT, MBR incl. logical
 * partitions, GPT) and exposes the ones the user mounts as "ro/<name>/..." through the VFS. Nothing here can write: the AHCI and
 * NVMe drivers have no write command and fat_ro.c never writes. Mounting needs an explicit opt-in. Names are short (sda1, nva2)
 * because the VFS path limit is 31 bytes. Not compiled into the hosted desktop (Track B has host_disks.c). */
#ifndef HOSTED
#define RD_MAX 8
typedef struct {
    uint8_t dev;                 /* 0 = SATA, 1 = NVMe, 2 = USB MSC */
    uint32_t lba, nsec;
    uint8_t fat_type;
    bool mounted;
    char name[12];
    fat_vol_t vol;
} rd_t;
static rd_t parts[RD_MAX];
static int nparts;
static bool scanned, tried[3];
static uint8_t sec[512];         /* scratch sector for the scan (single-threaded kernel) */

static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint32_t dev_sectors(int d) { return d == 0 ? ahci_sectors() : d == 1 ? nvme_sectors() : usb_msc_sectors(); }
static bool dev_read(int d, uint32_t lba, uint32_t count, void *buf) {
    if (!count || lba >= dev_sectors(d) || count > dev_sectors(d) - lba) return false;
    return d == 0 ? ahci_read(lba, count, buf) : d == 1 ? nvme_read(lba, count, buf) : usb_msc_read(lba, count, buf);
}

/* block callback handed to the FAT driver: only the partition's own sectors can be read */
static bool rd_read(void *ctx, uint32_t lba, uint32_t count, void *buf) {
    const rd_t *p = ctx;
    if (!count || lba < p->lba || lba - p->lba > p->nsec || count > p->nsec - (lba - p->lba)) return false;
    return dev_read(p->dev, lba, count, buf);
}

static void add_part(int dev, uint32_t lba, uint32_t nsec, int number) {
    if (nparts >= RD_MAX || !nsec || lba >= dev_sectors(dev) || nsec > dev_sectors(dev) - lba) return;
    rd_t *p = &parts[nparts];
    memset(p, 0, sizeof *p);
    p->dev = (uint8_t)dev; p->lba = lba; p->nsec = nsec;
    if (fat_mount(&p->vol, rd_read, p, lba) != FAT_OK) return;      /* not FAT16/32: not offered */
    p->fat_type = p->vol.fat_type;
    p->vol.mounted = 0;                                              /* a probe is not a mount */
    const char *pfx = (dev == 0) ? "sda" : (dev == 1) ? "nva" : "usb";
    if (number) ksnprintf(p->name, sizeof p->name, "%s%d", pfx, number);
    else ksnprintf(p->name, sizeof p->name, "%s", pfx);
    nparts++;
}

static void scan_gpt(int dev) {
    uint8_t hdr[96];
    if (!dev_read(dev, 1, 1, sec)) return;
    memcpy(hdr, sec, sizeof hdr);
    if (memcmp(hdr, "EFI PART", 8)) return;
    uint32_t lo = le32(hdr + 72), hi = le32(hdr + 76), count = le32(hdr + 80), esz = le32(hdr + 84);
    if (hi || lo < 2 || esz < 128 || esz > 512 || (esz & (esz - 1)) || !count) return;
    if (count > 128) count = 128;
    uint32_t per = 512 / esz;
    for (uint32_t i = 0; i < count && nparts < RD_MAX; i++) {
        if (i % per == 0 && !dev_read(dev, lo + i / per, 1, sec)) return;
        const uint8_t *e = sec + (i % per) * esz;
        bool used = false;
        for (int k = 0; k < 16; k++) if (e[k]) used = true;
        if (!used || le32(e + 36) || le32(e + 44)) continue;          /* unused, or beyond 2^32 sectors */
        uint32_t first = le32(e + 32), last = le32(e + 40);
        if (last < first) continue;
        add_part(dev, first, last - first + 1, (int)i + 1);               /* uses its own buffers: `sec` (the table sector) stays valid */
    }
}

static bool is_fat_type(uint8_t t) { return t == 0x04 || t == 0x06 || t == 0x0B || t == 0x0C || t == 0x0E || t == 0x14 || t == 0x16 || t == 0x1B || t == 0x1C || t == 0x1E; }

static void scan_mbr_chain(int dev, uint32_t ext_base) {
    uint32_t ebr = ext_base;
    for (int depth = 0, num = 5; depth < 8 && nparts < RD_MAX; depth++, num++) {
        uint8_t e[2][16];
        if (!dev_read(dev, ebr, 1, sec) || sec[510] != 0x55 || sec[511] != 0xAA) return;
        memcpy(e, sec + 446, 32);
        uint32_t start = le32(e[0] + 8), len = le32(e[0] + 12), nstart = le32(e[1] + 8);
        uint8_t t0 = e[0][4], t1 = e[1][4];
        if (len && is_fat_type(t0)) add_part(dev, ebr + start, len, num);
        if ((t1 != 0x05 && t1 != 0x0F && t1 != 0x85) || !nstart) return;
        ebr = ext_base + nstart;
    }
}

static void scan_dev(int dev) {
    if (!dev_sectors(dev) && !tried[dev]) {                           /* not brought up by ata_init(): try it once */
        tried[dev] = true;
        if (dev == 0) (void)ahci_init(); else if (dev == 1) (void)nvme_init(); else (void)usb_init();
    }
    if (!dev_sectors(dev) || !dev_read(dev, 0, 1, sec)) return;
    if (sec[510] != 0x55 || sec[511] != 0xAA) return;
    uint8_t mbr[64];
    memcpy(mbr, sec + 446, 64);
    bool boot_like = (sec[0] == 0xEB || sec[0] == 0xE9) && sec[11] == 0 && sec[12] == 2;   /* 512 bytes per sector in a BPB */
    if (boot_like) { int before = nparts; add_part(dev, 0, dev_sectors(dev), 0); if (nparts > before) return; }   /* whole-disk FAT ("superfloppy") */
    for (int i = 0; i < 4 && nparts < RD_MAX; i++) {
        const uint8_t *e = mbr + i * 16;
        uint8_t t = e[4]; uint32_t start = le32(e + 8), len = le32(e + 12);
        if (!len || !t) continue;
        if (t == 0xEE) { scan_gpt(dev); return; }
        if (t == 0x05 || t == 0x0F || t == 0x85) { scan_mbr_chain(dev, start); continue; }
        if (is_fat_type(t)) add_part(dev, start, len, i + 1);
    }
}

static void scan(void) {
    if (scanned) return;
    scanned = true;
    for (int d = 0; d < 3; d++) scan_dev(d);
}

/* ---- the same API the hosted build gets from host_disks.c ---- */
int host_rodisk_count(void) { scan(); return nparts; }
bool host_rodisk_info(int i, svc_rodisk_t *o) {
    scan();
    if (i < 0 || i >= nparts || !o) return false;
    const rd_t *p = &parts[i];
    memset(o, 0, sizeof *o);
    ksnprintf(o->dev, sizeof o->dev, "%s", p->name);
    ksnprintf(o->label, sizeof o->label, "%s disk", p->dev ? "NVMe" : "SATA");
    ksnprintf(o->fstype, sizeof o->fstype, "FAT%u", p->fat_type);
    o->size_mib = p->nsec / 2048u;
    o->mounted = p->mounted ? 1 : 0;
    return true;
}
int host_rodisk_mount(int i, bool explicit_opt_in) {
    scan();
    if (!explicit_opt_in || i < 0 || i >= nparts) return -1;
    rd_t *p = &parts[i];
    if (p->mounted) return 0;
    if (fat_mount(&p->vol, rd_read, p, p->lba) != FAT_OK) return -1;
    p->mounted = true;
    return 0;
}
int host_rodisk_unmount(int i) {
    if (i < 0 || i >= nparts) return -1;
    parts[i].mounted = false; parts[i].vol.mounted = 0;
    return 0;
}

bool host_ro_path(const char *p) { while (*p == '/') p++; return !strncmp(p, "ro", 2) && (p[2] == 0 || p[2] == '/'); }

/* "ro/<disk>/rest": find the mounted volume and the path inside it (no leading slash, as fat_ro.c wants) */
static rd_t *split(const char *path, const char **rest) {
    while (*path == '/') path++;
    path += 2;
    while (*path == '/') path++;
    char name[12]; size_t n = 0;
    while (path[n] && path[n] != '/') { if (n >= sizeof name - 1) return NULL; name[n] = path[n]; n++; }
    name[n] = 0;
    if (!n) return NULL;
    path += n;
    while (*path == '/') path++;
    for (int i = 0; i < nparts; i++) if (parts[i].mounted && !strcmp(parts[i].name, name)) { *rest = path; return &parts[i]; }
    return NULL;
}
static bool is_top(const char *path) { while (*path == '/') path++; path += 2; while (*path == '/') path++; return !*path; }

static size_t ro_utf8_trunc_len(const char *s, size_t max_bytes) {
    size_t n = strlen(s);
    if (n <= max_bytes) return n;
    n = max_bytes;
    while (n > 0 && ((unsigned char)s[n] & 0xC0u) == 0x80u) n--;      /* do not split a UTF-8 continuation byte */
    return n;
}
int host_ro_stat(const char *path, uint32_t *size, bool *is_dir) {
    if (!path) return -1;
    if (is_top(path)) { if (size) *size = 0; if (is_dir) *is_dir = true; return 0; }
    const char *rest; rd_t *p = split(path, &rest);
    if (!p) return -1;
    fat_ent_t e;
    if (fat_stat(&p->vol, rest, &e) != FAT_OK) return -1;
    if (size) *size = e.is_dir ? 0 : e.size;
    if (is_dir) *is_dir = e.is_dir;
    return 0;
}
int host_ro_readdir(const char *path, int idx, vfs_dirent_t *out) {
    if (!path || idx < 0 || !out) return -1;
    if (is_top(path)) {                                               /* "ro/" lists the mounted volumes */
        int seen = 0;
        for (int i = 0; i < nparts; i++) if (parts[i].mounted && seen++ == idx) {
            memset(out, 0, sizeof *out);
            size_t n = ro_utf8_trunc_len(parts[i].name, sizeof out->name - 1);
            memcpy(out->name, parts[i].name, n);
            out->name[n] = '\0';
            out->flags = 1u; return 0;
        }
        return -1;
    }
    const char *rest; rd_t *p = split(path, &rest);
    fat_ent_t e;
    if (!p || fat_readdir(&p->vol, rest, idx, &e) != 0) return -1;
    memset(out, 0, sizeof *out);
    size_t raw_len = strlen(e.name);
    size_t n = ro_utf8_trunc_len(e.name, sizeof out->name - 1);
    memcpy(out->name, e.name, n);
    out->name[n] = '\0';
    (void)raw_len;                                                    /* N7: explicit UTF-8-safe clamp to 31-byte VFS name cap */
    out->flags = e.is_dir ? 1u : 0u; out->size = e.is_dir ? 0 : e.size;
    return 0;
}
int host_ro_read(const char *path, uint32_t off, void *buf, uint32_t max) {
    if (!path || !buf) return -1;
    const char *rest; rd_t *p = split(path, &rest);
    if (!p) return -1;
    int r = fat_read(&p->vol, rest, off, buf, max);
    return r < 0 ? -1 : r;
}
#endif
