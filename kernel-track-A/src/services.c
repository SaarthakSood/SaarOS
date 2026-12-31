#include "system.h"
#include "vdrv.h"
#include "audio.h"
#include "acpi.h"

/* System services facade. The desktop talks ONLY to these functions; each one reports what the kernel really knows.
 * Where no driver exists the state is SVC_NO_DRIVER / SVC_NO_DEVICE / SVC_UNSUPPORTED - never an invented value. */

/* ---------------- PCI inventory ---------------- */
#define MAXPCI 48
static pci_dev_t pcid[MAXPCI];
static int npci;

void svc_init(void) {
    npci = 0;
    for (int b = 0; b < 8; b++)
        for (int s = 0; s < 32; s++) {
            uint32_t id0 = pci_read32((uint8_t)b, (uint8_t)s, 0, 0);
            if (id0 == 0xFFFFFFFFu) continue;
            bool multi = (pci_read32((uint8_t)b, (uint8_t)s, 0, 0x0C) >> 16) & 0x80;
            for (int f = 0; f < (multi ? 8 : 1) && npci < MAXPCI; f++) {
                uint32_t id = pci_read32((uint8_t)b, (uint8_t)s, (uint8_t)f, 0);
                if (id == 0xFFFFFFFFu) continue;
                uint32_t cc = pci_read32((uint8_t)b, (uint8_t)s, (uint8_t)f, 8);
                pcid[npci++] = (pci_dev_t){ (uint8_t)b, (uint8_t)s, (uint8_t)f, (uint8_t)(cc >> 24), (uint8_t)(cc >> 16), (uint8_t)(cc >> 8),
                                            (uint16_t)(id & 0xFFFF), (uint16_t)(id >> 16) };
            }
        }
}
int svc_pci_count(void) { return npci; }
const pci_dev_t *svc_pci_get(int i) { return i >= 0 && i < npci ? &pcid[i] : NULL; }

static const struct { uint16_t v, d; const char *name; } known[] = {
    { 0x8086, 0x100E, "Intel 82540EM Ethernet" }, { 0x8086, 0x10D3, "Intel 82574L Ethernet" }, { 0x8086, 0x153A, "Intel I217 Ethernet" },
    { 0x10EC, 0x8139, "Realtek RTL8139 Ethernet" }, { 0x10EC, 0x8168, "Realtek RTL8168 Ethernet" }, { 0x1AF4, 0x1000, "VirtIO network" },
    { 0x8086, 0x2415, "Intel AC'97 Audio" }, { 0x8086, 0x2668, "Intel HD Audio" }, { 0x8086, 0x293E, "Intel HD Audio" },
    { 0x1234, 0x1111, "Bochs/QEMU VGA" }, { 0x80EE, 0xBEEF, "VirtualBox Graphics" }, { 0x8086, 0x7020, "Intel PIIX3 USB (UHCI)" },
    { 0x8086, 0x24CD, "Intel ICH4 USB (EHCI)" }, { 0x8086, 0x2934, "Intel ICH9 USB (UHCI)" }, { 0x1B36, 0x000D, "QEMU xHCI USB" },
    { 0x1B36, 0x0010, "QEMU NVMe" },
};
void svc_pci_name(const pci_dev_t *d, char *out, size_t n) {
    for (unsigned i = 0; i < sizeof known / sizeof known[0]; i++)
        if (known[i].v == d->vendor && known[i].d == d->device) { ksnprintf(out, n, "%s", known[i].name); return; }
    ksnprintf(out, n, "PCI device %x:%x", d->vendor, d->device);
}
static svc_status_t find_class(int cls, int sub1, int sub2, const char *none_reason, const char *nodrv_reason) {
    svc_status_t s; memset(&s, 0, sizeof s);
    for (int i = 0; i < npci; i++)
        if (pcid[i].cls == cls && (pcid[i].sub == sub1 || pcid[i].sub == sub2)) {
            if (!s.devices) svc_pci_name(&pcid[i], s.name, sizeof s.name);
            s.devices++;
        }
    s.state = s.devices ? SVC_NO_DRIVER : SVC_NO_DEVICE;
    s.reason = s.devices ? nodrv_reason : none_reason;
    return s;
}
svc_status_t svc_ethernet(void) {
    svc_status_t s = find_class(2, 0, 0, "No wired adapter found", "Adapter found; run dhcp or nettest to bring up e1000");
#ifndef HOSTED
    if (e1000_mac()) { s.state = SVC_OK; s.reason = "Intel e1000 NIC driver + IPv4/UDP/TCP/DHCP ready"; }
#endif
    return s;
}
svc_status_t svc_wifi(void) {
    if (vdrv_is_enabled()) {
        svc_status_t s = { SVC_OK, 1, "Virtual Wi-Fi (test)", "Virtual Wi-Fi backend active (not physical hardware)" };
        return s;
    }
    return find_class(2, 0x80, 0x80, "No Wi-Fi adapter found (enable virtual drivers with 'vdrv on')", "Adapter found; no Wi-Fi driver yet");
}
svc_status_t svc_audio(void) {
    svc_status_t s = find_class(4, 1, 3, "No audio device found", "Device found; run 'beep' or audio_init() for AC'97");
    if (audio_ready()) { s.state = SVC_OK; s.reason = "Intel AC'97 audio driver ready"; }
    return s;
}
svc_status_t svc_usb(void) {
    svc_status_t s = find_class(0x0C, 3, 3, "No USB controller found", "xHCI HID + read-only USB MSC driver available");
    if (vdrv_is_enabled()) {
        s.state = SVC_OK;
        s.devices += vdrv_usb_count();
        if (!s.name[0]) ksnprintf(s.name, sizeof s.name, "Virtual USB Bus");
        s.reason = "Virtual USB bus active (plus xHCI HID/MSC)";
    }
    return s;
}
svc_status_t svc_bluetooth(void) {
    if (vdrv_is_enabled()) {
        svc_status_t s = { SVC_OK, 1, "Virtual Bluetooth (test)", "Virtual Bluetooth backend active (not physical hardware)" };
        return s;
    }
    svc_status_t s; memset(&s, 0, sizeof s);
    s.state = SVC_UNSUPPORTED; s.reason = "No Bluetooth stack (enable virtual drivers with 'vdrv on')";
    return s;
}
svc_battery_t svc_battery(void) {
    int pct = acpi_battery_percent();
    if (pct >= 0) {
        svc_battery_t b = { SVC_OK, pct, false, -1, "ACPI battery" };
        return b;
    }
    svc_battery_t b = { SVC_NO_DRIVER, -1, false, -1, "No hardware EC/ACPI battery driver" };
    return b;
}

/* ---------------- network backend registry ---------------- */
static const net_ops_t *net_ops;
void net_register(const net_ops_t *ops) { net_ops = ops; }
const net_ops_t *net_backend(void) { return net_ops; }
static const bt_ops_t *bt_ops;
void bt_register(const bt_ops_t *ops) { bt_ops = ops; }
const bt_ops_t *bt_backend(void) { return bt_ops; }

void svc_enable_test_backends(void) { vdrv_enable_all(true); net_ops = vdrv_wifi_ops(); bt_ops = vdrv_bt_ops(); }

/* ---------------- display ---------------- */
int svc_display_count(void) { return gui_active() ? 1 : 0; }
bool svc_display_info(int i, svc_display_t *d) {
    if (i != 0 || !gui_active()) return false;
    memset(d, 0, sizeof *d);
    d->w = (int)gfx_width(); d->h = (int)gfx_height(); d->bpp = 32; d->scale_pct = 100;
    d->brightness_supported = false; d->refresh_known = false;     /* VBE linear framebuffer: no backlight control, no mode timing readout */
    ksnprintf(d->adapter, sizeof d->adapter, "Unknown adapter");
    for (int k = 0; k < npci; k++) if (pcid[k].cls == 3) { svc_pci_name(&pcid[k], d->adapter, sizeof d->adapter); break; }
    return true;
}

/* ---------------- storage ---------------- */
int svc_storage_count(void) { return 2; }                          /* 0 = IDE disk (may be absent), 1 = RAM disk */
bool svc_storage_info(int i, svc_storage_t *s) {
    memset(s, 0, sizeof *s);
    if (i == 0) {
        ksnprintf(s->name, sizeof s->name, "Disk (IDE primary)"); ksnprintf(s->kind, sizeof s->kind, "SaarFS");
        s->present = ata_sectors() > 0;
        if (s->present) {
            s->total_kib = ata_sectors() / 2;
            s->formatted = s->mounted = fs_ready();
            if (s->mounted) s->used_kib = s->total_kib - fs_free_sectors() / 2;
        }
        return true;
    }
    if (i == 1) {
        uint32_t f, b; vfs_ram_usage(&f, &b);
        ksnprintf(s->name, sizeof s->name, "RAM disk (ram/)"); ksnprintf(s->kind, sizeof s->kind, "memory");
        s->present = s->mounted = s->formatted = s->is_volatile = true;
        s->total_kib = heap_size() / 1024; s->used_kib = (b + 1023) / 1024;
        return true;
    }
    return false;
}

/* ---------------- clock + preferences ---------------- */
static bool p24 = true, p_ok = true;
static int ptz;
bool pref_24h(void) { return p24; }
int pref_tz_minutes(void) { return ptz; }
bool pref_persisted(void) { return p_ok; }
static void pref_save(void) {
    char b[32];
    int n = ksnprintf(b, sizeof b, "SAAR1 %d %d\n", p24 ? 24 : 12, ptz);
    p_ok = fs_ready() && fs_write("settings.cfg", b, (uint32_t)n) == 0;
}
void pref_set_24h(bool on) { p24 = on; pref_save(); }
void pref_set_tz_minutes(int m) { if (m < -720) m = -720; if (m > 840) m = 840; ptz = m; pref_save(); }
void prefs_load(void) {
    char b[32]; int n = fs_ready() ? fs_read("settings.cfg", b, 31) : -1;
    if (n < 8) return;
    b[n] = 0;
    if (memcmp(b, "SAAR1 ", 6)) return;
    const char *p = b + 6;
    int fmt = 0; while (*p >= '0' && *p <= '9') fmt = fmt * 10 + (*p++ - '0');
    while (*p == ' ') p++;
    int sg = 1, v = 0; if (*p == '-') { sg = -1; p++; }
    while (*p >= '0' && *p <= '9') v = v * 10 + (*p++ - '0');
    if (fmt == 12 || fmt == 24) p24 = fmt == 24;
    if (v * sg >= -720 && v * sg <= 840) ptz = v * sg;
}
static int dfc(int y, int m, int d) {                              /* days since 1970-01-01 (proleptic Gregorian) */
    y -= m <= 2;
    int era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}
static void cfd(int z, int *y, int *m, int *d) {
    z += 719468;
    int era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097;
    int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1; *m = mp < 10 ? mp + 3 : mp - 9; *y = yoe + era * 400 + (*m <= 2);
}
int weekday_of_date(int y, int m, int d) { int w = (dfc(y, m, d) + 4) % 7; return w < 0 ? w + 7 : w; }   /* 1970-01-01 was a Thursday */
int days_in_month(int y, int m) {
    static const int dm[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    return m == 2 && ((y % 4 == 0 && y % 100) || y % 400 == 0) ? 29 : dm[m - 1];
}
bool clock_now(clock_t_ *c) {
    int h, m, s, y, mo, d;
    if (!rtc_time(&h, &m, &s) || !rtc_date(&y, &mo, &d)) return false;
    int day = dfc(y, mo, d), mins = h * 60 + m + ptz;
    while (mins < 0) { mins += 1440; day--; }
    while (mins >= 1440) { mins -= 1440; day++; }
    cfd(day, &c->y, &c->mo, &c->d);
    c->h = mins / 60; c->m = mins % 60; c->s = s; c->wd = weekday_of_date(c->y, c->mo, c->d);
    return true;
}
void clock_fmt_time(char *buf, size_t n, const clock_t_ *c) {
    if (p24) ksnprintf(buf, n, "%02d:%02d", c->h, c->m);
    else ksnprintf(buf, n, "%d:%02d %s", c->h % 12 ? c->h % 12 : 12, c->m, c->h < 12 ? "AM" : "PM");
}

/* read-only disks: hosted desktop = host_disks.c, bare-metal kernel = rodisk.c (FAT16/32 on SATA/NVMe) */
int  svc_rodisk_count(void) { return host_rodisk_count(); }
bool svc_rodisk_info(int i, svc_rodisk_t *o) { return host_rodisk_info(i, o); }
int  svc_rodisk_mount(int i, bool optin) { return host_rodisk_mount(i, optin); }
int  svc_rodisk_unmount(int i) { return host_rodisk_unmount(i); }
