#pragma once
#include "kernel.h"
/* ---- v8.8 desktop services. Every backend reports an HONEST state; nothing here fabricates hardware. ---- */

/* ---- clock + preferences (services.c) ---- */
typedef struct { int y, mo, d, h, m, s, wd; } clock_t_;          /* wd 0 = Sunday; already shifted by the user's UTC offset */
bool clock_now(clock_t_ *c);
void clock_fmt_time(char *buf, size_t n, const clock_t_ *c);     /* honours the 12/24 h preference */
int  weekday_of_date(int y, int m, int d);
int  days_in_month(int y, int m);
bool pref_24h(void);
int  pref_tz_minutes(void);                                       /* offset applied to the RTC, -720..+840 */
void pref_set_24h(bool on);
void pref_set_tz_minutes(int m);
bool pref_persisted(void);                                        /* true when the last change reached the disk */
void prefs_load(void);

/* ---- PCI inventory ---- */
typedef struct { uint8_t bus, slot, fn, cls, sub, prog; uint16_t vendor, device; } pci_dev_t;
int  svc_pci_count(void);
const pci_dev_t *svc_pci_get(int i);
void svc_pci_name(const pci_dev_t *d, char *out, size_t n);
void svc_init(void);                                              /* scan PCI once */

/* ---- generic subsystem status ---- */
typedef enum { SVC_OK = 0, SVC_NO_DRIVER, SVC_NO_DEVICE, SVC_UNSUPPORTED } svc_state_t;
typedef struct { svc_state_t state; int devices; char name[48]; const char *reason; } svc_status_t;
svc_status_t svc_ethernet(void);
svc_status_t svc_wifi(void);
svc_status_t svc_bluetooth(void);
svc_status_t svc_audio(void);
svc_status_t svc_usb(void);
typedef struct { svc_state_t state; int percent; bool charging; int minutes_left; const char *reason; } svc_battery_t;   /* percent/minutes_left = -1 when unknown */
svc_battery_t svc_battery(void);

/* network backend interface: a future Wi-Fi driver registers one of these. Default backend = none. */
typedef struct { char ssid[33]; int signal; bool secured, connected; } net_ap_t;
typedef struct {
    bool (*enabled)(void);
    int  (*set_enabled)(bool on);
    int  (*scan)(net_ap_t *out, int max);                         /* returns count */
    int  (*connect)(const char *ssid, const char *password);      /* 0 = ok */
    int  (*disconnect)(void);
    bool is_test;                                                 /* a developer test backend: the UI labels it, it never ships enabled */
} net_ops_t;
void net_register(const net_ops_t *ops);                          /* NULL = unregister */
const net_ops_t *net_backend(void);
typedef net_ops_t bt_ops_t;                                       /* Bluetooth uses the same shape (ssid = device name, secured = paired) */
void bt_register(const bt_ops_t *ops);
const bt_ops_t *bt_backend(void);
void svc_enable_test_backends(void);                              /* only when booted with "uitest-net": exercises the Wi-Fi list + password UI */

/* display */
typedef struct { int w, h, bpp, scale_pct; bool brightness_supported, refresh_known; char adapter[48]; } svc_display_t;
int  svc_display_count(void);
bool svc_display_info(int i, svc_display_t *d);

/* storage */
typedef struct { char name[32]; char kind[16]; uint32_t total_kib, used_kib; bool present, mounted, formatted, is_volatile; } svc_storage_t;
int  svc_storage_count(void);
bool svc_storage_info(int i, svc_storage_t *s);

/* ---- notification service (notify.c) ---- */
#define NOTIF_MAX 24
typedef struct { char app[16], title[40], body[80]; uint32_t when, tick, seq; bool read; } notif_t;
void notify_post(const char *app, const char *title, const char *body);   /* rate-limited and de-duplicated per app (see notify.c) */
void notify_set_limits(bool on);                                 /* false only in the self-test */
uint32_t notify_dropped(void);                                   /* posts dropped by the anti-spam rules */
int  notify_count(void);
bool notify_get(int i, notif_t *out);                             /* 0 = newest */
bool notify_dismiss(int i);
void notify_clear(void);
int  notify_unread(void);
void notify_mark_all_read(void);
uint32_t notify_last_seq(void);

/* ---- recoverable Trash (trash.c) ---- */
#define TRASH_MAX 32
typedef struct { char name[32]; uint32_t size, when, id; } trash_info_t;
int  trash_move(const char *name);        /* 0 ok, -1 not found/failed, -2 trash full, -3 not trashable (ram/, internal) */
int  trash_count(void);
bool trash_info(int i, trash_info_t *out);
int  trash_restore(int i);                /* 0 ok, -1 failed, -2 a file with that name exists */
int  trash_restore_all(void);             /* number restored (conflicts stay in Trash) */
int  trash_purge(int i);                  /* PERMANENT. 0 ok */
int  trash_empty(void);                   /* PERMANENT. number purged */
uint32_t trash_bytes(void);
void trash_reload(void);

/* ---- fs/vfs additions ---- */
int  fs_rename(const char *from, const char *to);                 /* 0 ok, -1 missing/bad name, -2 target exists */
int  vfs_rename(const char *from, const char *to);                /* SaarFS or ram/ (both names on the same backend) */
int  vfs_remove(const char *name);                                /* PERMANENT delete (callers go through trash first) */
void vfs_ram_usage(uint32_t *files, uint32_t *bytes);
/* v8.12 */
typedef struct { uint32_t files, dirs, bytes, sectors, max_len; } vfs_tree_t;
int  vfs_last_error(void);                                         /* FS_ERR_* of the last failed vfs call */
int  vfs_tree_stat(const char *path, vfs_tree_t *t);               /* file or folder: counts, bytes, disk sectors it needs */
int  vfs_read_at(const char *name, uint32_t off, void *buf, uint32_t n);
int  vfs_wopen(const char *name, uint32_t total);                  /* streaming writer: new data replaces the file only at vfs_wclose(true) */
int  vfs_wwrite(const void *data, uint32_t n);
int  vfs_wclose(bool commit);
int  vfs_copy_file(const char *from, const char *to, bool overwrite);   /* disk->disk: any size, copy-on-write */
int  vfs_copy(const char *from, const char *to);                   /* file or whole folder; target must not exist; all-or-nothing */
int  vfs_move(const char *from, const char *to);                   /* file or whole folder, same or other backend */
int  vfs_remove_tree(const char *path);                            /* PERMANENT: folder with everything inside */
int  zip_create(const char (*paths)[32], int n, const char *zip_path);              /* STORE-method .zip of files and folders */
int  zip_extract(const char *zip_path, const char *dest_dir, uint32_t *files, uint32_t *dirs);   /* into a NEW folder; all-or-nothing */
bool name_is_internal(const char *n);                             /* ".trash.*" bookkeeping files: never shown */

/* ---- launching apps with an argument (gui.c) ---- */
bool gui_launch_request(const char *app, const char *arg);        /* false = unknown app */
const char *gui_launch_arg(void);
const char *gui_running_app(void);                              /* name of the user program on screen, "system" when none */

/* ---- shell UI hooks shared by gui.c and panels.c ---- */
enum { PG_QUICK = 0, PG_NET, PG_BT, PG_SOUND, PG_DISPLAY, PG_POWER, PG_STORAGE, PG_USB, PG_NOTIF, PG_CAL, PG_COUNT };
extern uint32_t th_acc, th_acc2, th_on;                           /* brand colours, derived from the wallpaper */
void gui_glass(int x, int y, int w, int h, int r, uint32_t tint, int tint_a, int border_a);
void gui_request_restart(void);
void gui_open_window(int id);                                     /* 0 System, 1 About */
void panels_open_page(int page);                                  /* toggles when the page is already open */
void panels_close(void);
bool panels_is_open(void);
void panels_draw(int mx, int my);
void panels_draw_tray(int right_x, int y);                        /* pill ending at right_x */
int  panels_tray_width(void);
bool panels_click(int mx, int my);                                /* true = consumed */
bool panels_key(unsigned char c);                                 /* true = consumed */

/* ---- read-only host disk opt-in (Track B host disks; Track A FAT16/32 volumes on its SATA/NVMe disk) ---- */
typedef struct { char dev[16]; char label[32]; char fstype[16]; uint32_t size_mib; int32_t mounted; } svc_rodisk_t;
int  svc_rodisk_count(void);
bool svc_rodisk_info(int i, svc_rodisk_t *out);
int  svc_rodisk_mount(int i, bool explicit_opt_in);   /* refused (<0) unless explicit_opt_in; always MS_RDONLY|NOSUID|NODEV|NOEXEC */
int  svc_rodisk_unmount(int i);
/* hosted: host_disks.c; bare-metal kernel: rodisk.c */
int  host_rodisk_count(void);
bool host_rodisk_info(int i, svc_rodisk_t *out);
int  host_rodisk_mount(int i, bool explicit_opt_in);
int  host_rodisk_unmount(int i);
int  host_ro_readdir(const char *path, int idx, vfs_dirent_t *out);   /* path "ro/..." ; <0 = end/error */
int  host_ro_stat(const char *path, uint32_t *size, bool *is_dir);
int  host_ro_read(const char *path, uint32_t off, void *buf, uint32_t max);
bool host_ro_path(const char *path);                                  /* true if path is under ro/ */
