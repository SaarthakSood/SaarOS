#include "kernel.h"
#include "port.h"

#define IO  0x1F0
#define CTL 0x3F6

static uint32_t total;
static bool present;

/* SAFETY LOCK: physical disk writes are OFF by default, in every build, on every machine.
 * Real laptop disks hold Windows/other data; SaarFS format writes LBA 0.
 * A write is only possible when ALL of these hold:
 *   1. the kernel was built with -DSAAROS_TEST_DISK_WRITES (make TESTDISK=1; never in release/ISO builds),
 *   2. a hypervisor is present (CPUID.1:ECX[31]); this alone proves nothing, it is only one of the conditions,
 *   3. the disk is the legacy IDE disk and its IDENTIFY model is a known emulated disk (QEMU/VirtualBox/VMware).
 * AHCI and NVMe have no write path at all. */
static bool virt_model;                             /* set by ide_init() from the IDENTIFY model string */
#ifdef ATA_TEST_HOOKS
int ata_test_hv;                                    /* unit-test hook: stands in for the CPUID hypervisor bit */
__attribute__((unused)) static bool on_hypervisor(void) { return ata_test_hv != 0; }
#else
__attribute__((unused)) static bool on_hypervisor(void) {
    uint32_t a = 1, b, c, d;
    __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    return (c >> 31) & 1;                           /* CPUID.1:ECX[31] hypervisor present */
}
#endif
static bool model_is_virtual(const uint16_t *id) {
    char m[41];
    for (int i = 0; i < 20; i++) { m[2 * i] = (char)(id[27 + i] >> 8); m[2 * i + 1] = (char)(id[27 + i] & 0xFF); }
    m[40] = 0;
    static const char *const ok[] = { "QEMU HARDDISK", "VBOX HARDDISK", "VMware Virtual IDE" };
    for (unsigned k = 0; k < sizeof ok / sizeof ok[0]; k++) {
        unsigned n = 0; while (ok[k][n]) n++;
        unsigned j = 0; while (j < n && m[j] == ok[k][j]) j++;
        if (j == n) return true;
    }
    return false;
}
static bool use_ahci, use_nvme;
static uint32_t win_base, win_len;
static void win_scan(void);
static bool raw_read(uint32_t lba, uint32_t count, void *buf);
static bool raw_write(uint32_t lba, uint32_t count, const void *buf);
bool ata_writes_allowed(void) {
#ifdef SAAROS_TEST_DISK_WRITES
    return present && !use_ahci && !use_nvme && virt_model && on_hypervisor();
#else
    return false;
#endif
}

static int wait_ready(void) { for (int i = 0; i < 1000000; i++) { uint8_t s = inb(IO + 7); if (!(s & 0x80)) return s; } return -1; }
static int wait_drq(void) {
    for (int i = 0; i < 1000000; i++) {
        uint8_t s = inb(IO + 7);
        if (s & 0x21) return -1;                    /* ERR or DF */
        if (!(s & 0x80) && (s & 0x08)) return 0;    /* not busy, data request */
    }
    return -1;
}

static bool ide_init(void) {
    outb(CTL, 0x02);                                /* no interrupts: we poll */
    outb(IO + 6, 0xA0);                             /* primary bus, master drive */
    for (int i = 0; i < 4; i++) (void)inb(CTL);     /* 400 ns settle */
    outb(IO + 2, 0); outb(IO + 3, 0); outb(IO + 4, 0); outb(IO + 5, 0);
    outb(IO + 7, 0xEC);                             /* IDENTIFY */
    uint8_t s = inb(IO + 7);
    if (s == 0 || s == 0xFF) return false;          /* no drive */
    if (wait_ready() < 0) return false;
    if (inb(IO + 4) || inb(IO + 5)) return false;   /* not a plain ATA disk */
    if (wait_drq() < 0) return false;
    uint16_t id[256];
    insw(IO, id, 256);
    total = ((uint32_t)id[61] << 16) | id[60];
    virt_model = model_is_virtual(id);
    present = total != 0;
    return present;
}

/* Legacy IDE first (QEMU, old machines); otherwise AHCI/SATA (every modern PC). AHCI is read-only: ata_write() refuses. */
bool ata_init(void) {
    win_base = win_len = 0; virt_model = false; use_ahci = false; use_nvme = false; present = false; total = 0;
    if (ide_init()) { win_scan(); return true; }
    if (ahci_init()) { use_ahci = true; total = ahci_sectors(); present = total != 0; win_scan(); return present; }
    if (nvme_init()) { use_nvme = true; total = nvme_sectors(); present = total != 0; win_scan(); return present; }
    return false;
}

/* Partition window: when sector 0 is an MBR holding a SaarOS partition (type 0x53), SaarFS lives INSIDE it (logical LBA 0 = partition start) and
 * every access outside the window is refused. Disks without such a partition behave exactly as before (raw SaarFS at LBA 0). */
uint32_t ata_sectors(void) { return present ? (win_len ? win_len : total) : 0; }
static void win_scan(void) {
    uint8_t m[512]; win_base = win_len = 0;
    if (!present || !raw_read(0, 1, m) || m[510] != 0x55 || m[511] != 0xAA) return;
    for (int i = 0; i < 4; i++) {
        const uint8_t *e = m + 446 + 16 * i; uint32_t st, n;
        memcpy(&st, e + 8, 4); memcpy(&n, e + 12, 4);
        if (e[4] == 0x53 && st >= 1 && n >= 64 && st < total && n <= total - st) { win_base = st; win_len = n; return; }
    }
}
uint32_t io_disk_read_kib;                       /* Task Manager: total KiB read through ata_read (wraps at 4 TiB) */
bool ata_read(uint32_t lba, uint32_t count, void *buf) {
    bool ok;
    if (!win_len) ok = raw_read(lba, count, buf);
    else if (!count || lba >= win_len || count > win_len - lba) return false;
    else ok = raw_read(win_base + lba, count, buf);
    if (ok) io_disk_read_kib += count / 2;
    return ok;
}
bool ata_write(uint32_t lba, uint32_t count, const void *buf) {
    if (!win_len) return raw_write(lba, count, buf);
    if (!count || lba >= win_len || count > win_len - lba) return false;
    return raw_write(win_base + lba, count, buf);
}
/* Installer. Only ever acts on a COMPLETELY BLANK disk (first 1 MiB all zero) and only where ata_writes_allowed() (virtual IDE disk in a test build). */
int ata_disk_state(void) {
    uint8_t m[512]; if (!present) return ATA_DISK_NONE;
    if (!raw_read(0, 1, m)) return ATA_DISK_FOREIGN;
    if (m[510] == 0x55 && m[511] == 0xAA) return win_len ? ATA_DISK_SAAROS : ATA_DISK_FOREIGN;
    if (!memcmp(m, "SAARFS01", 8)) return ATA_DISK_RAWFS;
    static uint8_t z[512 * 8];
    for (uint32_t l = 0; l < 2048 && l + 8 <= total; l += 8) { if (!raw_read(l, 8, z)) return ATA_DISK_FOREIGN; for (unsigned i = 0; i < sizeof z; i++) if (z[i]) return ATA_DISK_FOREIGN; }
    return ATA_DISK_BLANK;
}
bool ata_install(void) {
    if (!ata_writes_allowed() || ata_disk_state() != ATA_DISK_BLANK || total < 2048 + 64) return false;
    uint8_t m[512]; memset(m, 0, sizeof m); uint8_t *e = m + 446; uint32_t st = 2048, n = total - 2048;
    e[0] = 0x80; e[1] = 0xFE; e[2] = 0xFF; e[3] = 0xFF; e[4] = 0x53; e[5] = 0xFE; e[6] = 0xFF; e[7] = 0xFF;
    memcpy(e + 8, &st, 4); memcpy(e + 12, &n, 4); m[510] = 0x55; m[511] = 0xAA;
    if (!raw_write(0, 1, m)) return false;
    win_scan();
    return win_len == n && fs_format() && (fs_mount() || true);
}

static bool raw_read(uint32_t lba, uint32_t count, void *buf) {
    if (!present || !count || lba + count > total) return false;
    if (use_ahci) return ahci_read(lba, count, buf);
    if (use_nvme) return nvme_read(lba, count, buf);
    uint8_t *p = buf;
    while (count) {
        uint32_t n = count > 128 ? 128 : count;
        if (wait_ready() < 0) return false;
        outb(IO + 6, 0xE0 | ((lba >> 24) & 0x0F));
        outb(IO + 2, (uint8_t)n);
        outb(IO + 3, lba & 0xFF); outb(IO + 4, (lba >> 8) & 0xFF); outb(IO + 5, (lba >> 16) & 0xFF);
        outb(IO + 7, 0x20);                         /* READ SECTORS */
        for (uint32_t i = 0; i < n; i++) { if (wait_drq() < 0) return false; insw(IO, p, 256); p += 512; }
        lba += n; count -= n;
    }
    return true;
}

static bool raw_write(uint32_t lba, uint32_t count, const void *buf) {
    if (!ata_writes_allowed()) return false;        /* default: never write (see SAFETY LOCK) */
    if (!present || !count || lba + count > total) return false;
    const uint8_t *p = buf;
    while (count) {
        uint32_t n = count > 128 ? 128 : count;
        if (wait_ready() < 0) return false;
        outb(IO + 6, 0xE0 | ((lba >> 24) & 0x0F));
        outb(IO + 2, (uint8_t)n);
        outb(IO + 3, lba & 0xFF); outb(IO + 4, (lba >> 8) & 0xFF); outb(IO + 5, (lba >> 16) & 0xFF);
        outb(IO + 7, 0x30);                         /* WRITE SECTORS */
        for (uint32_t i = 0; i < n; i++) { if (wait_drq() < 0) return false; outsw(IO, p, 256); p += 512; }
        lba += n; count -= n;
    }
    outb(IO + 7, 0xE7);                             /* flush cache */
    return wait_ready() >= 0;
}
