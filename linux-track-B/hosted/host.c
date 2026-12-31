/* SaarOS hosted shim (Track B): lets the SaarOS desktop (gui.c, gfx.c, panels.c ...) run as a normal Linux program.
 * Screen: /dev/fb0 (SAAROS_FB=/dev/fb0) or headless (SAAROS_HEADLESS=<frames> dumps /tmp/saaros_frame.ppm and exits).
 * Input : evdev (/dev/input/event*). Files: host dir $SAAROS_HOME (default /tmp/saaros-home).
 * Native SaarOS apps (user-mode binaries) are NOT available yet: usermode_spawn() fails, the desktop shows "App could not start". */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <sys/wait.h>
#include "update_check.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <time.h>
#include <errno.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <linux/fb.h>
#include <linux/kd.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include "kernel.h"
#include "theme_engine.h"
void store_ui_open(void);
void hexo_ui_open(void);
void gui_launcher_test(const char *q); void gui_launcher_enter(int sel);
#include "proc.h"
#include "system.h"

/* ---------- output ---------- */
void kprintf(const char *f, ...) { va_list a; va_start(a, f); vfprintf(stderr, f, a); va_end(a); }
int  ksnprintf(char *b, size_t n, const char *f, ...) { va_list a; va_start(a, f); int r = vsnprintf(b, n, f, a); va_end(a); return r; }
void vga_clear(void) {}
/* Dock "Office": leave a request file for /usr/local/bin/saaros-session, which runs LibreOffice full screen and then restarts the desktop. */
int wlhost_launch(const char *what);
int host_launch_external(const char *what) {
    bool br = !strcmp(what, "brave");
    if (!getenv("SAAROS_OFFICE_KIOSK") && wlhost_launch(what) == 0) { if (br) notify_post("Brave", "Starting Brave", "The window opens in a few seconds."); else notify_post("Office", "Starting LibreOffice", "The window opens in a few seconds."); return 1; }     /* 1 = started as a window of this desktop: no hand-off, no restart */
    mkdir("/run/saaros", 0755);
    FILE *f = fopen("/run/saaros/launch", "w"); if (!f) return -1;
    fprintf(f, "%s\n", what); fclose(f); return 0;
}
void system_reset(void) { fflush(NULL); exit(0); }

/* ---------- memory ---------- */
void *kmalloc(size_t n) { return calloc(1, n); }
void  kfree(void *p) { free(p); }
uint32_t heap_size(void) { return 64u << 20; }
uint32_t heap_free_bytes(void) { return 32u << 20; }
static uint32_t meminfo_kib(const char *key) {
    FILE *f = fopen("/proc/meminfo", "r"); if (!f) return 0; char l[128]; uint32_t v = 0;
    while (fgets(l, sizeof l, f)) if (!strncmp(l, key, strlen(key))) { v = (uint32_t)strtoul(l + strlen(key), NULL, 10); break; }
    fclose(f); return v;
}
uint32_t pmm_total_count(void) { return meminfo_kib("MemTotal:") / 4; }
uint32_t pmm_free_count(void)  { return meminfo_kib("MemAvailable:") / 4; }
/* kernel code keeps physical addresses in uint32_t: hand out memory below 4 GiB (MAP_32BIT) so those casts stay valid */
uint32_t pmm_alloc_contiguous(uint32_t n) { void *p = mmap(NULL, (size_t)n * 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0); return p == MAP_FAILED ? 0 : (uint32_t)(uintptr_t)p; }
void     pmm_free_frame(uint32_t a) { munmap((void *)(uintptr_t)a, 4096); }
bool pci_find(uint16_t v, uint16_t d, uint8_t *b, uint8_t *s, uint8_t *f) { (void)v; (void)d; (void)b; (void)s; (void)f; return false; }
uint32_t pci_read32(uint8_t b, uint8_t s, uint8_t f, uint8_t o) { (void)b; (void)s; (void)f; (void)o; return 0; }
void pci_write32(uint8_t b, uint8_t s, uint8_t f, uint8_t o, uint32_t v) { (void)b; (void)s; (void)f; (void)o; (void)v; }

/* ---------- time ---------- */
static uint64_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000; }
uint32_t timer_ticks(void) { return (uint32_t)(now_ms() / 10); }
uint32_t timer_hz(void) { return 100; }
void timer_sleep_ms(uint32_t ms) { usleep(ms * 1000); }
bool rtc_date(int *y, int *m, int *d) { time_t t = time(NULL); struct tm *l = localtime(&t); *y = l->tm_year + 1900; *m = l->tm_mon + 1; *d = l->tm_mday; return true; }
bool rtc_time(int *h, int *m, int *s) { time_t t = time(NULL); struct tm *l = localtime(&t); *h = l->tm_hour; *m = l->tm_min; *s = l->tm_sec; return true; }

/* ---------- screen ---------- */
/* ---------- KMS (DRM dumb buffer): preferred on real hardware; fbdev emulation is only the fallback ---------- */
static int drmfd = -1, use_kms; static uint32_t kms_fb_id, kms_w, kms_h, kms_pitch; static uint8_t *kms_map; static size_t kms_size;
static bool kms_open(void) {
    for (int c = 0; c < 4 && drmfd < 0; c++) { char p[32]; snprintf(p, sizeof p, "/dev/dri/card%d", c); drmfd = open(p, O_RDWR | O_CLOEXEC); }
    if (drmfd < 0) return false;
    ioctl(drmfd, DRM_IOCTL_SET_MASTER, 0);
    struct drm_mode_card_res res; memset(&res, 0, sizeof res);
    if (ioctl(drmfd, DRM_IOCTL_MODE_GETRESOURCES, &res) || !res.count_connectors || !res.count_crtcs) goto fail;
    uint32_t *conns = calloc(res.count_connectors, 4), *crtcs = calloc(res.count_crtcs, 4), *encs = calloc(res.count_encoders + 1, 4);
    res.connector_id_ptr = (uint64_t)(uintptr_t)conns; res.crtc_id_ptr = (uint64_t)(uintptr_t)crtcs; res.encoder_id_ptr = (uint64_t)(uintptr_t)encs; res.fb_id_ptr = 0;
    uint32_t nconn = res.count_connectors, ncrtc = res.count_crtcs; res.count_fbs = 0;
    if (ioctl(drmfd, DRM_IOCTL_MODE_GETRESOURCES, &res)) goto fail;
    /* try internal panels (eDP/LVDS/DSI) before external outputs; with a single connected output the order is irrelevant */
    uint32_t order[64]; uint32_t no = 0;
    for (int pass = 0; pass < 2; pass++)
        for (uint32_t i = 0; i < nconn && no < 64; i++) {
            struct drm_mode_get_connector t; memset(&t, 0, sizeof t); t.connector_id = conns[i];
            if (ioctl(drmfd, DRM_IOCTL_MODE_GETCONNECTOR, &t)) { if (pass == 1) order[no++] = i; continue; }
            int internal = t.connector_type == 14 || t.connector_type == 7 || t.connector_type == 16;   /* eDP, LVDS, DSI */
            if ((pass == 0) == internal) order[no++] = i;
        }
    for (uint32_t oi = 0; oi < no; oi++) {
        uint32_t i = order[oi];
        struct drm_mode_get_connector gc; memset(&gc, 0, sizeof gc); gc.connector_id = conns[i];
        if (ioctl(drmfd, DRM_IOCTL_MODE_GETCONNECTOR, &gc) || gc.connection != 1 || !gc.count_modes) continue;
        struct drm_mode_modeinfo *modes = calloc(gc.count_modes, sizeof *modes); uint32_t *ce = calloc(gc.count_encoders + 1, 4);
        uint32_t nm = gc.count_modes; gc.modes_ptr = (uint64_t)(uintptr_t)modes; gc.encoders_ptr = (uint64_t)(uintptr_t)ce; gc.count_props = 0; gc.props_ptr = 0; gc.prop_values_ptr = 0;
        if (ioctl(drmfd, DRM_IOCTL_MODE_GETCONNECTOR, &gc) || !nm) continue;
        uint32_t crtc = 0;
        if (gc.encoder_id) { struct drm_mode_get_encoder ge; memset(&ge, 0, sizeof ge); ge.encoder_id = gc.encoder_id; if (!ioctl(drmfd, DRM_IOCTL_MODE_GETENCODER, &ge)) crtc = ge.crtc_id; }
        if (!crtc) crtc = crtcs[0];
        /* mode order: SAAROS_MODE=WxH if it exists, then the first (preferred) mode, then the others (at most 8 tries) */
        uint32_t try_[9]; int nt = 0; unsigned ew = 0, eh = 0; const char *em = getenv("SAAROS_MODE"); if (em) sscanf(em, "%ux%u", &ew, &eh);
        if (ew) for (uint32_t m = 0; m < nm; m++) if (modes[m].hdisplay == ew && modes[m].vdisplay == eh) { try_[nt++] = m; break; }
        for (uint32_t m = 0; m < nm && nt < 9; m++) { int dup = 0; for (int k = 0; k < nt; k++) if (try_[k] == m) dup = 1; if (!dup) try_[nt++] = m; }
        for (int ti = 0; ti < nt && ti < 8; ti++) {
            struct drm_mode_modeinfo *mo = &modes[try_[ti]];
            struct drm_mode_create_dumb cd; memset(&cd, 0, sizeof cd); cd.width = mo->hdisplay; cd.height = mo->vdisplay; cd.bpp = 32;
            if (ioctl(drmfd, DRM_IOCTL_MODE_CREATE_DUMB, &cd)) continue;
            struct drm_mode_fb_cmd fb; memset(&fb, 0, sizeof fb); fb.width = cd.width; fb.height = cd.height; fb.pitch = cd.pitch; fb.bpp = 32; fb.depth = 24; fb.handle = cd.handle;
            if (ioctl(drmfd, DRM_IOCTL_MODE_ADDFB, &fb)) continue;
            struct drm_mode_map_dumb md; memset(&md, 0, sizeof md); md.handle = cd.handle;
            if (ioctl(drmfd, DRM_IOCTL_MODE_MAP_DUMB, &md)) continue;
            kms_map = mmap(NULL, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, drmfd, (off_t)md.offset);
            if (kms_map == MAP_FAILED) { kms_map = NULL; continue; }
            memset(kms_map, 0, cd.size);
            struct drm_mode_crtc cr; memset(&cr, 0, sizeof cr); uint32_t cid = conns[i];
            cr.crtc_id = crtc; cr.fb_id = fb.fb_id; cr.set_connectors_ptr = (uint64_t)(uintptr_t)&cid; cr.count_connectors = 1; cr.mode_valid = 1; cr.mode = *mo;
            if (ioctl(drmfd, DRM_IOCTL_MODE_SETCRTC, &cr)) {
                fprintf(stderr, "[host] KMS: mode %ux%u refused (%s)%s\n", mo->hdisplay, mo->vdisplay, strerror(errno), ti + 1 < nt ? ", trying the next one" : "");
                munmap(kms_map, cd.size); kms_map = NULL; continue;
            }
            kms_fb_id = fb.fb_id; kms_w = cd.width; kms_h = cd.height; kms_pitch = cd.pitch; kms_size = cd.size;
            fprintf(stderr, "[host] KMS: %ux%u dumb buffer on connector %u (%u mode(s), %u connector(s))\n", kms_w, kms_h, conns[i], nm, nconn);
            return true;
        }
    }
fail:
    close(drmfd); drmfd = -1; return false;
}
static int dirty_ok = 1;        /* cleared if the driver rejects clip rectangles: then we flush the whole buffer */
static void kms_dirty(int y0, int y1, int x0, int x1) {
    struct drm_mode_fb_dirty_cmd d; memset(&d, 0, sizeof d); d.fb_id = kms_fb_id;
    struct drm_clip_rect cl = { (unsigned short)x0, (unsigned short)y0, (unsigned short)(x1 + 1), (unsigned short)(y1 + 1) };
    if (dirty_ok && y1 >= y0) { d.clips_ptr = (uint64_t)(uintptr_t)&cl; d.num_clips = 1; if (ioctl(drmfd, DRM_IOCTL_MODE_DIRTYFB, &d) == 0) return; if (errno == EINVAL) { dirty_ok = 0; fprintf(stderr, "[host] KMS: driver rejects dirty rectangles, flushing whole buffer\n"); } d.clips_ptr = 0; d.num_clips = 0; }
    if (ioctl(drmfd, DRM_IOCTL_MODE_DIRTYFB, &d) < 0 && (errno == ENODEV || errno == EIO || errno == ENOENT)) { fprintf(stderr, "[host] GPU device went away (driver handover); exiting so systemd restarts us\n"); exit(1); }
}

static uint32_t sw, sh, *stage; static int fbfd = -1; static uint8_t *fbmem; static uint32_t fbpitch, fbbytes;

/* Brave follows the theme through a supported Chromium policy: ask the root helper (saaros-theme.path) by writing ONE validated line when the accent changes (max 1/s). */
static void theme_request_sync(void) {
    static unsigned last_gen; static time_t last_t; static unsigned last_acc = 0xFFFFFFFF;
    if (th_gen == last_gen || time(NULL) == last_t || th_pal.acc == last_acc) return;
    const char *path = getenv("SAAROS_THEME_REQ"); if (!path) path = "/run/saaros-theme/request";
    last_gen = th_gen; last_t = time(NULL); last_acc = th_pal.acc;
    char b[32]; int n = snprintf(b, sizeof b, "SAART-POLICY1 #%06x\n", th_pal.acc & 0xFFFFFF);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600); if (fd < 0) return;   /* no helper dir (dev run): nothing to do */
    if (write(fd, b, (size_t)n) < 0) { /* best effort */ }
    close(fd);
}
static int headless_frames = -1, frame_no;
uint32_t *host_fb_map(uint32_t *w, uint32_t *h) {
    const char *dev = getenv("SAAROS_FB"), *hl = getenv("SAAROS_HEADLESS");
    if (hl) { headless_frames = atoi(hl); const char *r = getenv("SAAROS_RES"); unsigned a = 1280, b = 720; if (r) sscanf(r, "%ux%u", &a, &b); sw = a; sh = b; }
    else {
        { int t = open("/dev/tty", O_RDWR); if (t < 0) t = open("/dev/tty0", O_RDWR); if (t >= 0)   /* /dev/tty = our own VT (owned by the service user); tty0 is root-only */ { ioctl(t, KDSETMODE, KD_GRAPHICS); /* keep it open: fbcon stays off while we run */ } }
        if (!dev && kms_open()) { sw = kms_w; sh = kms_h; fbpitch = kms_pitch; fbmem = kms_map; fbbytes = (uint32_t)kms_size; use_kms = 1; stage = calloc((size_t)sw * sh, 4); *w = sw; *h = sh; return stage; }
        fprintf(stderr, "[host] KMS unavailable, falling back to fbdev\n");
        fbfd = open(dev ? dev : "/dev/fb0", O_RDWR);
        if (fbfd < 0) { perror("saaros: open framebuffer"); return NULL; }
        struct fb_var_screeninfo v; struct fb_fix_screeninfo f;
        if (ioctl(fbfd, FBIOGET_VSCREENINFO, &v) || ioctl(fbfd, FBIOGET_FSCREENINFO, &f)) { perror("saaros: fb ioctl"); return NULL; }
        if (v.bits_per_pixel != 32) { fprintf(stderr, "saaros: need 32 bpp framebuffer, have %u\n", v.bits_per_pixel); return NULL; }
        sw = v.xres; sh = v.yres; fbpitch = f.line_length; fbbytes = f.smem_len;
        fbmem = mmap(NULL, fbbytes, PROT_READ | PROT_WRITE, MAP_SHARED, fbfd, 0);
        if (fbmem == MAP_FAILED) { perror("saaros: mmap fb"); return NULL; }
    }
    stage = calloc((size_t)sw * sh, 4); *w = sw; *h = sh; return stage;
}
static void dump_ppm(const char *path) {
    FILE *f = fopen(path, "wb"); if (!f) return; fprintf(f, "P6\n%u %u\n255\n", sw, sh);
    for (uint32_t i = 0; i < sw * sh; i++) { uint32_t p = stage[i]; fputc((p >> 16) & 255, f); fputc((p >> 8) & 255, f); fputc(p & 255, f); }
    fclose(f);
}
static void host_check_guard_alert(void);
void host_store_poll(void); void store_ui_pump(void); int hexo_poll(void); void hexo_ui_pump(void);
void host_present(void) {
    host_store_poll(); store_ui_pump(); hexo_poll(); hexo_ui_pump(); host_check_guard_alert();
    theme_request_sync();
    if (headless_frames >= 0) { ++frame_no; if (frame_no == 2 && getenv("SAAROS_WALLPAPER")) wallpaper_set(atoi(getenv("SAAROS_WALLPAPER"))); if (frame_no == 6 && getenv("SAAROS_OPEN")) { const char *o = getenv("SAAROS_OPEN"); if (!strcmp(o, "store")) store_ui_open(); else if (!strcmp(o, "hexo")) hexo_ui_open(); }   /* test hook */ if (frame_no == 3 && getenv("SAAROS_THEME_MODE")) theme_set_mode(atoi(getenv("SAAROS_THEME_MODE"))); if (frame_no == 3 && getenv("SAAROS_THEME_HUE")) theme_set_hue(atoi(getenv("SAAROS_THEME_HUE")));   /* test hooks */   /* test hook */ if (frame_no == 5 && getenv("SAAROS_LAUNCHER")) gui_launcher_test(getenv("SAAROS_LAUNCHER"));   /* test hook: open the launcher with this query */ if (frame_no == 40 && getenv("SAAROS_LAUNCHER_ENTER")) gui_launcher_enter(atoi(getenv("SAAROS_LAUNCHER_ENTER")));   /* test hook */ if (frame_no == 5 && getenv("SAAROS_LAUNCH")) { const char *ar = getenv("SAAROS_LAUNCH_ARG"); gui_launch_request(getenv("SAAROS_LAUNCH"), ar ? ar : ""); }   /* test hook */ if (frame_no % 100 == 0) { char pn[64]; snprintf(pn, sizeof pn, "/tmp/saaros_f%d.ppm", frame_no); dump_ppm(pn); } if (frame_no >= headless_frames) { dump_ppm("/tmp/saaros_frame.ppm"); fprintf(stderr, "[host] dumped frame %d\n", frame_no); exit(0); } usleep(10000); return; }
    { static unsigned fr; static uint64_t t0; struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); uint64_t t = (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000; if (!t0) t0 = t;
      if (++fr % 30 == 0) fprintf(stderr, "[host] heartbeat: %u frames in %llu ms\n", fr, (unsigned long long)(t - t0)); }
    static uint32_t *prev; if (!prev) prev = calloc((size_t)sw * sh, 4);       /* only rows that changed go to the (slow) framebuffer */
    int dy0 = (int)sh, dy1 = -1, dx0 = (int)sw, dx1 = -1;
    for (uint32_t y = 0; y < sh; y++) {
        uint32_t *a = stage + (size_t)y * sw, *b = prev + (size_t)y * sw;
        if (memcmp(a, b, (size_t)sw * 4)) {
            uint32_t l = 0, r = sw - 1; while (l < r && a[l] == b[l]) l++; while (r > l && a[r] == b[r]) r--;   /* changed span of this row */
            memcpy(fbmem + (size_t)y * fbpitch, a, (size_t)sw * 4); memcpy(b, a, (size_t)sw * 4);
            if ((int)y < dy0) dy0 = (int)y; dy1 = (int)y; if ((int)l < dx0) dx0 = (int)l; if ((int)r > dx1) dx1 = (int)r;
        }
    }
    if (use_kms && dy1 >= 0) kms_dirty(dy0, dy1, dx0, dx1);          /* nothing changed: nothing to flush */
    usleep(8000);
}

/* ---------- input: evdev lives in hostin.c (linux/input.h clashes with kernel.h KEY_* macros) ---------- */
void hin_set_sens(int v); int hin_get_sens(void);
void hin_init(int w, int h); void hin_poll(void); int hin_getkey(void);
void hin_mouse(int *x, int *y, uint8_t *b); void hin_set_bounds(int w, int h); void hin_set_pos(int x, int y);
static bool in_up; static void in_ensure(void) { if (!in_up) { hin_init((int)sw, (int)sh); in_up = true; } }
static int pend = -1;
bool keyboard_haschar(void) { in_ensure(); if (pend >= 0) return true;
    { static const char *inj; if (!inj) { inj = getenv("SAAROS_KEYS"); if (!inj) inj = ""; } if (*inj && frame_no >= 12) { pend = (unsigned char)(*inj == '~' ? '\t' : *inj); inj++; return true; } }   /* test hook: typed keys ('~' = Tab) */ hin_poll(); pend = hin_getkey(); return pend >= 0; }
char keyboard_getchar(void) { while (!keyboard_haschar()) usleep(5000); char c = (char)pend; pend = -1; return c; }
void mouse_get(int *x, int *y, uint8_t *b) { in_ensure(); hin_poll(); hin_mouse(x, y, b); }
void mouse_set_bounds(int w, int h) { in_ensure(); hin_set_bounds(w, h); }
void mouse_set_pos(int x, int y) { in_ensure(); hin_set_pos(x, y); }

/* ---------- storage: the REAL SaarFS/VFS code runs on a disk IMAGE FILE under $SAAROS_HOME (never on a real disk) ---------- */
static const char *home(void) { const char *h = getenv("SAAROS_HOME"); if (!h) h = "/tmp/saaros-home"; mkdir(h, 0755); return h; }
static int imgfd = -1; static uint32_t img_sectors;
bool ata_init(void) {
    char p[512]; snprintf(p, sizeof p, "%s/disk.img", home());
    imgfd = open(p, O_RDWR | O_CREAT, 0644); if (imgfd < 0) return false;
    uint64_t want = 64ull << 20; struct stat st; if (fstat(imgfd, &st) == 0 && (uint64_t)st.st_size < want) if (ftruncate(imgfd, (off_t)want)) return false;
    img_sectors = (uint32_t)(want / 512); return true;
}
uint32_t ata_sectors(void) { return img_sectors; }
bool ata_writes_allowed(void) { return imgfd >= 0; }
bool ata_read(uint32_t lba, uint32_t n, void *buf) { return imgfd >= 0 && pread(imgfd, buf, (size_t)n * 512, (off_t)lba * 512) == (ssize_t)n * 512; }
bool ata_write(uint32_t lba, uint32_t n, const void *buf) { return imgfd >= 0 && pwrite(imgfd, buf, (size_t)n * 512, (off_t)lba * 512) == (ssize_t)n * 512; }
void kputc(char c) { fputc(c, stderr); }

/* ---------- power and update check ---------- */
/* what = "poweroff" | "reboot" | "suspend". Only on the installed system, so a developer run never powers off the dev machine. */
int host_power(const char *what) {
    if (access("/usr/local/bin/saaros-session", X_OK) != 0) return -1;
    fflush(NULL);
    pid_t p = fork();
    if (p < 0) return -1;
    if (p == 0) { execl("/usr/bin/systemctl", "systemctl", what, (char *)NULL); _exit(127); }
    int st;
    if (waitpid(p, &st, 0) < 0) return 0;
    return WIFEXITED(st) && WEXITSTATUS(st) == 0 ? 0 : -1;
}
static int upd_fd = -1;
static char upd_buf[64];
static size_t upd_len;
/* 0 started, -1 no https URL configured, -2 failed */
int host_update_start(void) {
    char url[256] = "";
    FILE *f = fopen("/etc/saaros/update-url", "r");
    if (f) { if (!fgets(url, sizeof url, f)) url[0] = 0; fclose(f); }
    url[strcspn(url, "\r\n ")] = 0;
    if (strncmp(url, "https://", 8)) return -1;
    int fd[2];
    if (pipe(fd)) return -2;
    pid_t p = fork();
    if (p < 0) { close(fd[0]); close(fd[1]); return -2; }
    if (p == 0) {
        dup2(fd[1], 1); close(fd[0]); close(fd[1]);
        execl("/usr/bin/curl", "curl", "-fsL", "--proto", "=https", "--proto-redir", "=https", "--max-time", "10", "--max-filesize", "1024", url, (char *)NULL);
        _exit(127);
    }
    close(fd[1]);
    fcntl(fd[0], F_SETFL, O_NONBLOCK);
    upd_fd = fd[0]; upd_len = 0;
    return 0;
}
/* 1 = finished, msg filled */
int host_update_poll(char *msg, unsigned long cap) {
    if (upd_fd < 0) return 0;
    ssize_t n = read(upd_fd, upd_buf + upd_len, sizeof upd_buf - 1 - upd_len);
    if (n > 0) { upd_len += (size_t)n; if (upd_len < sizeof upd_buf - 1) return 0; }
    else if (n < 0 && (errno == EAGAIN || errno == EINTR)) return 0;
    close(upd_fd); upd_fd = -1;
    waitpid(-1, NULL, WNOHANG);
    upd_buf[upd_len] = 0;
    upd_buf[strcspn(upd_buf, "\r\n ")] = 0;
    int r = upd_compare(upd_buf, OS_VERSION);
    if (r < 0) snprintf(msg, cap, "Could not check for updates.");
    else if (r) snprintf(msg, cap, "Version %s is available (you have %s).", upd_buf, OS_VERSION);
    else snprintf(msg, cap, "You have the latest version (%s).", OS_VERSION);
    return 1;
}

/* ---------- hardware control ---------- */
int hw_control(uint32_t op, uint32_t arg) {
    (void)arg;
    switch (op) {
    case HW_SHUTDOWN: return host_power("poweroff");
    case HW_REBOOT:   return host_power("reboot");
    case HW_MEM_FREE_KIB: return (int)meminfo_kib("MemAvailable:");
    case HW_MEM_TOTAL_KIB: return (int)meminfo_kib("MemTotal:");
    case HW_UPTIME_MS: return (int)now_ms();
    case HW_DISPLAY_W: return (int)sw; case HW_DISPLAY_H: return (int)sh;
    case HW_NPROCS: return gui_active() ? 2 : 1; case HW_CPU_USAGE: return 0; case HW_CPU_SLEEP: return 0;
    case HW_KBD_LAYOUT_GET: return kbd_get_layout();
    case HW_KBD_LAYOUT_SET: return kbd_set_layout((int)arg) ? 0 : -1;
    case HW_THEME: return theme_hw(arg);
    case HW_ACCENT: return gui_accent((int)arg);               /* was missing: accent returned -1 = white buttons */
    case HW_RODISK_COUNT: return host_rodisk_count();
    case HW_RODISK_MOUNTED: { svc_rodisk_t d; return host_rodisk_info((int)arg, &d) ? d.mounted : -1; }
    case HW_RODISK_MOUNT: return (arg & 0x10000u) ? host_rodisk_mount((int)(arg & 0xFFFF), true) : -1;     /* only an explicit click passes the opt-in bit */
    case HW_RODISK_UNMOUNT: return host_rodisk_unmount((int)(arg & 0xFFFF));
    case HW_MOUSE_SENS_GET: return hin_get_sens();
    case HW_MOUSE_SENS_SET: if (arg < 25 || arg > 300) return -1; hin_set_sens((int)arg); return 0;
    }
    return -1;
}

/* ---------- wallpapers: wall_count / wall_table come from build/walls.o (generated from kernel-track-A/assets/wall by Track A's tools/mkwallS.py, see Makefile) ---------- */

#include "launcher_search.h"
void gui_launcher_recent_add(const char *id);
static void host_recent_path(char *buf, size_t cap) {
    snprintf(buf, cap, "%s/recent_apps", home());
}
static void host_recent_load(void) {
    char p[512]; host_recent_path(p, sizeof p);
    int fd = open(p, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return;
    char buf[512]; ssize_t n = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (n <= 0) return;
    buf[n] = '\0';
    /* Load lines in reverse order so the top line stays most-recent. */
    const char *lines[LSEARCH_MAX_RECENT]; size_t nl = 0;
    char *cur = buf;
    while (*cur && nl < LSEARCH_MAX_RECENT) {
        char *end = cur;
        while (*end && *end != '\n' && *end != '\r') end++;
        if (end > cur) lines[nl++] = cur;
        if (!*end) break;
        *end = '\0';
        cur = end + 1;
        while (*cur == '\n' || *cur == '\r') cur++;
    }
    for (size_t i = nl; i > 0; i--) gui_launcher_recent_add(lines[i - 1]);
}
void host_recent_save(const lsearch_state_t *st) {
    if (!st) return;
    char p[512]; host_recent_path(p, sizeof p);
    int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return;
    size_t n = lsearch_recent_count(st);
    for (size_t i = 0; i < n; i++) {
        const char *id = lsearch_recent_id_at(st, i);
        if (!id || !id[0]) continue;
        char line[64];
        int len = snprintf(line, sizeof line, "%s\n", id);
        if (len > 0 && write(fd, line, (size_t)len) < 0) break;
    }
    close(fd);
}
/* hexoshield-guard (root service) appends to this file; show each new detection once */
static void host_check_guard_alert(void) {
    static long seen; static int tick; struct stat st;
    if (++tick % 100 || stat("/run/hexoshield/alert", &st) != 0) return;
    if ((long)st.st_size < seen) seen = 0;
    if ((long)st.st_size > seen) notify_post("HexoShield", "Malware blocked", "See /run/hexoshield/alert. A cut network returns after a restart.");
    seen = (long)st.st_size;
}
static void host_check_integrity_alert(void) {
    const char *flag = getenv("SAAROS_INTEGRITY_FLAG");
    if (!flag) flag = "/run/saaros-integrity-FAILED";
    if (access(flag, F_OK) == 0) {
        notify_post("Security", "Integrity check failed", "System files failed verification. Inspect /run/saaros-integrity-FAILED.");
    }
}
void host_crash_guard_init(void); int host_crash_selftest(void);
int wlhost_built(void);
extern const uint32_t wall_count;
int main(int argc, char **argv) {
    if (getenv("SAAROS_BUILDINFO")) { printf("saaros-desktop wayland=%d walls=%u\n", wlhost_built(), (unsigned)wall_count); return 0; }   /* used by tools/check_release.sh */
    (void)argc; (void)argv; home();
    host_crash_guard_init();
    if (getenv("SAAROS_SELFTEST")) return host_crash_selftest() ? 1 : 0;
    if (ata_init()) { if (!fs_mount()) fs_format(); }
    svc_init(); prefs_load(); host_recent_load(); host_check_integrity_alert();
    gui_demo(); return 0;
}
