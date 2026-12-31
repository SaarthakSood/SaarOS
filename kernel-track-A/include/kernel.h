#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdbool.h>
#include "multiboot.h"
#include "dirty_rect.h"

#define OS_NAME    "SaarOS"
#define OS_VERSION "0.15.3"
#define OS_ARCH    "x86_64"

/* user-mode memory: one 4 MiB window, the only memory ring 3 may touch */
#define USER_BASE 0x00800000ull
#define USER_SIZE 0x00400000ull

/* linker symbols */
extern uint8_t kernel_start[], kernel_end[];

/* CPU state pushed by isr.S (long mode always pushes ss:rsp) */
typedef struct {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t int_no, err_code;
    uint64_t rip, cs, rflags, rsp, ss;
} regs_t;
typedef void (*irq_handler_t)(regs_t *);

/* string.c */
#ifdef HOSTED
#include <string.h>
#else
void  *memset(void *d, int c, size_t n);
void  *memcpy(void *d, const void *s, size_t n);
void  *memmove(void *d, const void *s, size_t n);
int    memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
int    strcmp(const char *a, const char *b);
int    strncmp(const char *a, const char *b, size_t n);
char  *strstr(const char *h, const char *n);
#endif

/* output: vga.c serial.c kprintf.c */
void vga_init(void);
void vga_clear(void);
void vga_putc(char c);
void vga_set_color(uint8_t attr);
void serial_init(void);
void serial_putc(char c);
void kputc(char c);
void kputs(const char *s);
void kprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));   /* %d %u %x %p, l/ll prefixes; %p = 0x + 16 hex digits */
int  ksnprintf(char *buf, size_t n, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
void paging_guard_stack(void);                   /* unmap the lowest page of the boot stack */
bool paging_in_stack_guard(uint64_t rsp);
void kpanic(const char *msg) __attribute__((noreturn));
void system_reset(void) __attribute__((noreturn));

/* cpu: gdt.c idt.c */
void gdt_init(void);
void idt_init(void);
void irq_install_handler(int irq, irq_handler_t h);

/* drivers */
void     timer_init(uint32_t hz);
uint32_t timer_ticks(void);
uint32_t timer_hz(void);
void     timer_sleep_ms(uint32_t ms);
void     keyboard_init(void);
char     keyboard_getchar(void);     /* blocking */
void     mouse_init(void);
void     mouse_feed(uint8_t byte);   /* decodes PS/2 3-byte packets (called from IRQ12) */
void     mouse_get(int *x, int *y, uint8_t *buttons);   /* buttons: bit0 left, bit1 right, bit2 middle */
void     mouse_set_bounds(int w, int h);
void     mouse_set_pos(int x, int y);
bool     keyboard_haschar(void);
#include "kbd_layouts.h"

/* memory */
void     pmm_init(multiboot_info_t *mbi);                /* frames below 4 GiB only (the identity-mapped window) */
uint32_t pmm_alloc_frame(void);                 /* physical addr, 0 = fail */
uint32_t pmm_alloc_contiguous(uint32_t frames); /* physical addr, 0 = fail */
void     pmm_free_frame(uint32_t addr);                 /* drops one reference; the frame is freed when the last one goes */
void     pmm_ref_inc(uint32_t addr);                    /* another address space maps this frame (copy-on-write) */
uint32_t pmm_ref_get(uint32_t addr);
uint32_t pmm_free_count(void);                  /* in frames (4 KiB) */
uint32_t pmm_total_count(void);
void     heap_init(void);
void    *kmalloc(size_t n);
void     kfree(void *p);
uint32_t heap_size(void);
uint32_t heap_free_bytes(void);
void     paging_init(void);
bool     paging_is_enabled(void);
uint64_t paging_translate_identity(uint64_t address);
uint64_t *paging_pml4(void);

/* v8.13 stage 2: per-process address spaces (vmm.c) */
typedef struct vm_space vm_space_t;
vm_space_t *vmm_space_new(void);                  /* own PML4 + private 4 MiB user window (demand-zero) + own VMM region */
vm_space_t *vmm_space_clone(vm_space_t *src);     /* fork: eager copy of every populated page */
void        vmm_space_destroy(vm_space_t *s);     /* frees every frame and table; refuses the live or boot space */
void        vmm_switch(vm_space_t *s);            /* load CR3; NULL = boot space */
vm_space_t *vmm_current(void);
vm_space_t *vmm_boot_space(void);

/* top level */
void shell_run(void);
void selftest_run(bool exit_after);

/* pci.c */
bool     pci_find(uint16_t vendor, uint16_t device, uint8_t *bus, uint8_t *slot, uint8_t *fn);
uint32_t pci_read32(uint8_t bus, uint8_t slot, uint8_t fn, uint8_t off);
void     pci_write32(uint8_t bus, uint8_t slot, uint8_t fn, uint8_t off, uint32_t v);
bool     pci_find_class(uint8_t cls, uint8_t sub, uint8_t prog, uint8_t *bus, uint8_t *slot, uint8_t *fn);
void     paging_mark_uncached(uint64_t addr, uint64_t len);
uint64_t paging_map_mmio(uint64_t phys, uint64_t len);   /* map + uncache a register block (any physical address); returns the virtual address, 0 = failed; boot time only */
/* ahci.c: SATA (AHCI) disk, READ-ONLY by design (never writes to a real disk) */
bool     ahci_init(void);
uint32_t ahci_sectors(void);
bool     ahci_read(uint32_t lba, uint32_t count, void *buf);

/* xhci.c: USB 3 host controller, polling, HID boot keyboard + mouse on root ports only */
bool     usb_init(void);
uint32_t usb_msc_sectors(void);
bool     usb_msc_read(uint32_t lba, uint32_t count, void *buf);
void     usb_poll(void);                    /* called from the timer tick */
void     keyboard_feed(uint8_t scancode);   /* PS/2 set-1 byte (also used by USB keyboards) */
void     mouse_inject(int dx, int dy, uint8_t buttons);   /* relative motion from a USB mouse, dy positive = down */

/* e1000.c: Intel e1000 NIC, polling */
bool     e1000_init(void);
const uint8_t *e1000_mac(void);
bool     e1000_link_up(void);
bool     e1000_send(const void *frame, uint32_t len);
uint32_t e1000_recv(void *buf, uint32_t max);
void     e1000_shutdown(void);
bool     e1000_selftest(void);

/* nvme.c: NVMe disk, READ-ONLY by design (only the READ I/O opcode exists in the driver) */
bool     nvme_init(void);
uint32_t nvme_sectors(void);
bool     nvme_read(uint32_t lba, uint32_t count, void *buf);

/* gfx.c : 32-bit linear framebuffer (Bochs/QEMU/VirtualBox VBE), double buffered, 8x16 font */
#define RGB(r, g, b) (((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b))
bool     gfx_init(uint32_t w, uint32_t h);
bool     gfx_set_boot_fb(uint64_t addr, uint32_t pitch, uint32_t w, uint32_t h, uint32_t bpp);   /* UEFI GOP / VBE framebuffer from the bootloader (fixed mode) */
bool     gfx_boot_fb_active(void);
void     gfx_pref_mode(uint32_t w, uint32_t h);      /* boot-time resolution request (cmdline res=WxH); 0,0 = default */
bool     gfx_init_best(void);                        /* tries the preferred mode, then standard fallbacks; false = no VBE */
bool     gfx_set_mode(uint32_t w, uint32_t h);       /* change resolution while running (Bochs/QEMU/VirtualBox adapter only); false = nothing changed */
bool     gfx_mode_possible(uint32_t w, uint32_t h);  /* would gfx_set_mode(w,h) be tried: not GOP, size and video memory fit */
void     gfx_close(void);                 /* back to text mode */
uint32_t gfx_width(void);
uint32_t gfx_height(void);
void     gfx_pixel(int x, int y, uint32_t c);
void     gfx_back_save(int x, int y, int w, int h, uint32_t *buf);        /* pointer plane: lift/put back a rectangle of the back buffer */
void     gfx_back_restore(int x, int y, int w, int h, const uint32_t *buf);
uint32_t gfx_hw_pixel(int x, int y);      /* reads the real framebuffer (for tests) */
void     gfx_rect(int x, int y, int w, int h, uint32_t c);
void     gfx_char(int x, int y, char ch, uint32_t fg);
void     gfx_text(int x, int y, const char *s, uint32_t fg);
void     gfx_flip(void);
void     gfx_flip_dirty(const dirty_t *d);
void     gui_demo(void);

/* user mode: usermode.c syscall.c */
int      usermode_spawn(const char *name, int slot);   /* v8.14: start a native app as a scheduled process; pid or -1 */
int      usermode_run(const char *name, uint32_t *exit_code);   /* 0 = ran, -1 = unknown program */
const char *usermode_prog_name(int i);                          /* NULL when i is past the last program */
void     usermode_exit(uint32_t code) __attribute__((noreturn));
void     syscall_handler(regs_t *r);
/* linux.c: Linux x86-64 binary compatibility stage 1 (static ELF64 + Linux syscall ABI via SYSCALL; see LINUX_COMPAT.md) */
void     linux_init(void);
bool     linux_rng_secure_available(void);
void     linux_syscall(regs_t *r);
int      linux_run_prog(const char *name, uint32_t *code);   /* embedded test program; 0 = ran, -1 unknown, -2..-5 see linux_strerr */
int      linux_run_file(const char *path, uint32_t *code);   /* ELF in the VFS */
int      linux_elf_check(const uint8_t *img, uint32_t len);   /* 0 = the loader's validation accepts it, <0 = reason (self-test) */
const char *linux_prog_name(int i);
const char *linux_strerr(int e);
const char *linux_capture(void);                              /* stdout/stderr text of the last Linux process (first 2 KiB) */
void     linux_missing_report(void);

/* ata.c fs.c : primary-master IDE disk (PIO) + SaarFS, a small hierarchical metadata filesystem */
bool     ata_init(void);
uint32_t ata_sectors(void);                                  /* 0 = no disk */
bool     ata_read(uint32_t lba, uint32_t count, void *buf);
bool     ata_write(uint32_t lba, uint32_t count, const void *buf);
bool     ata_writes_allowed(void);
enum { ATA_DISK_NONE, ATA_DISK_BLANK, ATA_DISK_RAWFS, ATA_DISK_SAAROS, ATA_DISK_FOREIGN };
int      ata_disk_state(void);                               /* BLANK = first 1 MiB all zero (only state the installer accepts) */
bool     ata_install(void);                                  /* MBR + SaarOS partition (0x53) + SaarFS inside it; VM test builds only */
void     selftest_install(int phase);
bool     fs_mount(void);                                     /* true if a valid SaarFS is on the disk */
bool     fs_format(void);                                    /* ERASES the disk's file table */
bool     fs_ready(void);
int      fs_write(const char *name, const void *data, uint32_t len);   /* 0 = ok, -1 = fail */
int      fs_read(const char *name, void *buf, uint32_t max);           /* bytes read, -1 = not found */
int      fs_list(int idx, char *name32, uint32_t *size);               /* 0 = ok, -1 = no more files */
int      fs_delete(const char *name);
int      fs_stat(const char *name, uint32_t *size, bool *is_dir);
int      fs_mkdir(const char *name);
int      fs_rmdir(const char *name);
int      fs_readdir(const char *path, int idx, char *name32, uint32_t *size, bool *is_dir);
uint32_t fs_free_sectors(void);                               /* real free space: every gap between extents counts */
uint32_t fs_largest_free(void);                               /* biggest single extent a new file could get */
/* v8.12: error reporting, volume state, integrity check, copy */
enum { FS_ERR_NONE = 0, FS_ERR_NOFS, FS_ERR_RO, FS_ERR_NAME, FS_ERR_NAMELEN, FS_ERR_NOENT, FS_ERR_EXIST, FS_ERR_NOTDIR,
       FS_ERR_ISDIR, FS_ERR_NOTEMPTY, FS_ERR_TABLE_FULL, FS_ERR_NOSPC, FS_ERR_IO, FS_ERR_INVAL, FS_ERR_TOOBIG,
       FS_ERR_PARTIAL, FS_ERR_UNSUPP, FS_ERR_BADARCHIVE };
enum { FS_STATE_NONE = 0, FS_STATE_UNFORMATTED, FS_STATE_OK, FS_STATE_DAMAGED, FS_STATE_UNSUPPORTED };
typedef struct { uint32_t state, readonly, total_sectors, free_sectors, largest_free, used_entries, max_entries, files, dirs,
                 data_bytes, reserved_sectors, inplace_writes; } fs_info_t;
typedef struct { uint32_t entries, files, dirs, errors, bad_super, bad_name, duplicates, orphans, bad_extent, overlaps; } fs_check_t;
int         fs_state(void);                                  /* FS_STATE_* */
bool        fs_readonly(void);                               /* true when mounted read-only because the table is damaged */
int         fs_last_error(void);                             /* FS_ERR_* of the most recent failed fs_* call */
const char *fs_strerror(int err);
void        fs_info(fs_info_t *out);
int         fs_check(fs_check_t *out);                       /* 0 = consistent, -1 = errors (counts in *out); never writes */
int         fs_copy(const char *from, const char *to, bool overwrite);   /* any size, copy-on-write */
int         fs_read_at(const char *name, uint32_t off, void *buf, uint32_t n);   /* bytes read (0 = end of file), -1 error */
int         fs_wopen(const char *name, uint32_t total);      /* stream a file of exactly `total` bytes into a NEW extent... */
int         fs_wwrite(const void *data, uint32_t n);
int         fs_wclose(bool commit);                          /* ...and switch to it only on commit (all bytes written) */
uint32_t    fs_stat_inplace(void);                           /* overwrites that had to reuse the old extent (disk nearly full) */

/* gui.c : desktop, windows, events for user-mode apps */
typedef struct { int type, a, b, c; } gui_event_t;
enum { EV_NONE = 0, EV_KEY = 1, EV_MOUSE_DOWN = 2, EV_MOUSE_UP = 3, EV_CLOSE = 4, EV_MOUSE_MOVE = 5, EV_MOUSE_RIGHT = 6 };
#define GUI_TITLE_H 38
#define GUI_APP_X   140
#define GUI_APP_Y   50
bool     gui_begin(void);                  /* start graphics + desktop state */
void     gui_end(void);
bool     gui_active(void);
void     gui_render_once(void);
bool     gui_set_mode(int w, int h);                  /* resolution change while the desktop runs; false = nothing changed */
int      gui_accent(int which);            /* theme colour derived from the wallpaper: 0 accent, 1 text on accent, 2 light accent (0xRRGGBB) */
void     vfs_set_owner(int pid);   /* fds opened from now on belong to this native process (0 = legacy single-app path) */
void     vfs_reset_owner(int pid);
int      gui_app_window_create(int w, int h, const char *title);
void     gui_app_window_destroy(void);
bool     gui_app_target(bool on);          /* route gfx_* drawing into the app canvas (true) or the screen (false) */
uint32_t gui_app_pixel(int x, int y);
bool     gui_next_event(gui_event_t *e, bool block);
void     gfx_target(uint32_t *buf, uint32_t w, uint32_t h);
void     selftest_persist(void);
void     selftest_rodisk(int expect_volumes);   /* boot with "selftest-rodisk=N" + a FAT test disk (make test-rodisk) */

/* ---- modern rendering (gfx.c, font_metrics.c): anti-aliased Inter text, rounded rects, soft shadows ---- */
#define FONT_FACES   4          /* 0 Regular 14, 1 SemiBold 14, 2 Regular 22, 3 Light 38 */
#define FONT_NGLYPHS 99
typedef struct { uint32_t off; uint8_t w, h; int8_t bx, by; uint16_t adv8; } font_glyph_t;
extern const font_glyph_t font_glyphs[FONT_FACES][FONT_NGLYPHS];
extern const int font_ascent[FONT_FACES], font_height[FONT_FACES];
extern const uint8_t font_data[];
#define CORNER_TL 1
#define CORNER_TR 2
#define CORNER_BL 4
#define CORNER_BR 8
#define CORNER_ALL 15
uint32_t gfx_blend(uint32_t dst, uint32_t src, uint32_t alpha);     /* alpha 0..255 */
/* exact (x+127)/255 for x <= 65025 without a divide (checked over the whole range) */
#define DIV255(x) ((((x) + 128u) + (((x) + 128u) >> 8)) >> 8)
static inline uint32_t blend_inl(uint32_t d, uint32_t s, uint32_t a) {   /* same result as gfx_blend, inlinable */
    if (a >= 255) return s;
    if (a == 0) return d;
    uint32_t ia = 255 - a;
    uint32_t r = ((d >> 16) & 255) * ia + ((s >> 16) & 255) * a;
    uint32_t g = ((d >> 8) & 255) * ia + ((s >> 8) & 255) * a;
    uint32_t b = (d & 255) * ia + (s & 255) * a;
    return (DIV255(r) << 16) | (DIV255(g) << 8) | DIV255(b);
}
int  gfx_text_width(const char *s, int face);
int  gfx_text_width8(const char *s, int face);                      /* same, in 1/8 pixel units (exact) */
void gfx_text_aa(int x, int y, const char *s, uint32_t color, int face);   /* y = top of the line box */
void gfx_rrect(int x, int y, int w, int h, int r, uint32_t color, int alpha, int corners);
void gfx_shadow(int x, int y, int w, int h, int r, int dy, int spread, int alpha);
void gfx_blit_argb(int x, int y, int w, int h, const uint32_t *src);              /* straight-alpha ARGB sprite (alpha in the top byte) */
extern const uint32_t icon_files[], icon_notepad[], icon_calc[], icon_settings[], icon_trash[], icon_power[], icon_system[], icon_about[];                   /* 44x44 dock icons (src/icons.c, made by tools/mkicons.py) */
void gfx_set_clear_keys(bool on, uint32_t bg, uint32_t card);
int  gfx_mean_luma(int x, int y, int w, int h);
void gfx_blit_round_bottom(int x, int y, int w, int h, const uint32_t *src, int r);
/* v8.7 "Ember" primitives */
void gfx_glow(int x, int y, int w, int h, int r, int dy, int spread, int alpha, uint32_t color);   /* coloured soft shadow */
void gfx_rrect_grad(int x, int y, int w, int h, int r, uint32_t top, uint32_t bot, int alpha, int corners);
void gfx_rrect_ring(int x, int y, int w, int h, int r, int thick, uint32_t color, int alpha);
void gfx_glass(int x, int y, int w, int h, int r, const uint32_t *blur, uint32_t tint, int tint_a);
void gfx_box_blur(const uint32_t *src, uint32_t *dst, int w, int h, int rad, bool vertical);
void gfx_box_blur_ref(const uint32_t *src, uint32_t *dst, int w, int h, int rad, bool vertical);   /* slow reference (tests) */
void gfx_line(int x0, int y0, int x1, int y1, uint32_t color, int alpha);
bool rtc_date(int *year, int *month, int *day);
void gfx_copy_to_back(const uint32_t *src);                          /* whole-screen image */
bool rtc_time(int *h, int *m, int *s);

/* ---- v8: VFS + file descriptors (vfs.c) ---- */
#define VFS_O_RDONLY 0
#define VFS_O_WRONLY 1
#define VFS_O_RDWR   2
#define VFS_O_CREAT  0x40
#define VFS_O_TRUNC  0x200
#define VFS_O_APPEND 0x400
#define VFS_SEEK_SET 0
#define VFS_SEEK_CUR 1
#define VFS_SEEK_END 2
int  vfs_open(const char *name, int flags);          /* fd >= 3, or -1. "ram/..." = ramdisk, else SaarFS */
int  vfs_close(int fd);
int  vfs_read(int fd, void *buf, uint32_t n);        /* fd 0 = stdin */
int  vfs_write(int fd, const void *buf, uint32_t n); /* fd 1,2 = console */
int  vfs_lseek(int fd, int off, int whence);
int  vfs_readdir(int idx, char *name32, uint32_t *size);
int  vfs_finddir(const char *name, uint32_t *size);
typedef struct { char name[32]; uint32_t size, flags; } vfs_dirent_t; /* flags bit 0 = directory */
int  vfs_stat(const char *name, uint32_t *size, bool *is_dir);
int  vfs_mkdir(const char *name);
int  vfs_rmdir(const char *name);
int  vfs_readdir_path(const char *path, int idx, vfs_dirent_t *out);
void vfs_reset(void);                                /* close every open fd */

/* ---- v8: hardware control (hw.c) behind SYS_HW ---- */
enum { HW_SHUTDOWN = 1, HW_REBOOT = 2, HW_MEM_FREE_KIB = 3, HW_MEM_TOTAL_KIB = 4, HW_UPTIME_MS = 5,
       HW_MOUSE_SENS_GET = 6, HW_MOUSE_SENS_SET = 7, HW_CPU_USAGE = 8, HW_CPU_SLEEP = 9, HW_NPROCS = 10,
       HW_DISPLAY_W = 11, HW_DISPLAY_H = 12, HW_ACCENT = 13,
       HW_RODISK_COUNT = 14, HW_RODISK_MOUNTED = 15, HW_RODISK_MOUNT = 16, HW_RODISK_UNMOUNT = 17,
       HW_KBD_LAYOUT_GET = 18, HW_KBD_LAYOUT_SET = 19,
       HW_DISPLAY_MODE_COUNT = 20, HW_DISPLAY_MODE_AT = 21, HW_DISPLAY_MODE_SET = 22, HW_THEME = 23, HW_DISK_READ_KIB = 24, HW_NET_BYTES_KIB = 25 };   /* display modes: COUNT = switchable sizes (-1 if the adapter cannot switch, e.g. UEFI GOP), AT(i) = w<<16|h, SET(w<<16|h) = 0 or -1 */   /* read-only disks: Track B host disks, Track A FAT16/32 volumes; MOUNT needs arg = index | 0x10000 (the explicit user click) */

/* ---- v8.3: wallpapers (wallpaper.c, jpeg.c). index 0 = built-in procedural "Aurora", 1.. = embedded JPEGs ---- */
#define WALL_NAME_MAX 32
bool jpeg_decode(const uint8_t *data, size_t len, uint32_t *out, int ow, int oh);
bool jpeg_dims(const uint8_t *data, size_t len, int *w, int *h);
int  wallpaper_count(void);                                 /* including Aurora */
bool wallpaper_name(int idx, char *name32);
bool wallpaper_render(int idx, uint32_t *out, int w, int h);   /* true = JPEG decoded into out; false = idx 0 or decode failed: caller draws Aurora */
int  wallpaper_current(void);
enum { WP_FILL, WP_FIT, WP_STRETCH, WP_MODES };               /* how an image maps to the screen: crop-to-cover / letterbox / distort */
int  wallpaper_mode(void);
bool wallpaper_scale_test(const uint32_t *src, int iw, int ih, uint32_t *out, int dw, int dh, int m);   /* selftest hook */
int  wallpaper_set_mode(int mode);                          /* applies live, saves; -1 = bad mode */
int  wallpaper_set(int idx);                                /* applies live when the desktop is up, saves to SaarFS; -1 = bad index */
void wallpaper_load_saved(void);                            /* reads wall.cfg from SaarFS (no-op without a disk) */
void gui_theme_apply(void);                             /* repaint after a palette change (mode / manual hue) */
void gui_wallpaper_apply(void);                             /* gui.c: re-render the desktop background */
int  hw_control(uint32_t op, uint32_t arg);          /* -1 = unsupported/invalid */
void mouse_set_sensitivity(int percent);             /* 25..300 */
int  mouse_get_sensitivity(void);
int  cpu_usage_percent(void);                        /* 0..100, refreshed once a second */
void cpu_usage_tick(void);                           /* called from the PIT handler */
extern uint64_t user_heap_base, user_heap_limit, user_brk;

/* ---- v8: 4 KiB VMM, demand paging, mmap (vmm.c) ---- */
#define VMM_BASE 0x0000008000000000ull     /* 512 GiB: PML4 slot 1, reached by a real 4-level walk */
#define VMM_END  0x0000010000000000ull     /* 1 TiB */
#define VMM_PROT_READ  1
#define VMM_PROT_WRITE 2
void     vmm_init(void);
uint64_t vmm_mmap_at(uint64_t addr, uint64_t len, int prot, bool replace);   /* fixed address in the VMM region; replace=false fails (0) if anything overlaps */
uint64_t vmm_mremap(uint64_t old, uint64_t oldsz, uint64_t newsz, bool maymove);
uint64_t vmm_mmap(uint64_t len, int prot);                 /* reserves address space, frames come on first touch. 0 = fail */
int      vmm_munmap(uint64_t addr, uint64_t len);          /* 0 = ok */
int      vmm_mprotect(uint64_t addr, uint64_t len, int prot);   /* prot 0 = PROT_NONE */
bool     vmm_handle_fault(uint64_t addr, uint64_t err);    /* called by the #PF handler first */
bool     vmm_user_ok(uint64_t addr, uint64_t len, bool write);
uint64_t vmm_translate(uint64_t va);
int vmm_mark_shared(uint64_t addr, uint64_t len);          /* page-aligned range whose pages all own frames: fork() will share them writable instead of COW */
bool vmm_is_shared(uint64_t va);
uint32_t vmm_mapped_pages(void);
void     vmm_reset_user(void);

/* ---- v8: special key codes delivered by keyboard_getchar() (>= 0x80, never printable) ---- */
#define KEY_LEFT 0x80
#define KEY_RIGHT 0x81
#define KEY_UP 0x82
#define KEY_DOWN 0x83
#define KEY_HOME 0x85
#define KEY_END 0x86
#define HK_SNAP_LEFT 0x90       /* Super|Alt + Left / Right / Up / Down */
#define HK_SNAP_RIGHT 0x91
#define HK_SNAP_MAX 0x92
#define HK_SNAP_RESTORE 0x93
#define HK_LAUNCHER 0x94        /* Alt + Space */
#define HK_DESK_PREV 0x95       /* Ctrl + Super|Alt + Left / Right */
#define HK_DESK_NEXT 0x96
#define HK_QUICK 0x97           /* Alt + Q : Quick Settings */
#define HK_NOTIF 0x98           /* Alt + N : notification centre */
#define HK_FILES 0x99           /* Alt + F : File Manager */

/* ---- perf.c: TSC counters, serial report (CONFIG_PERF) ---- */
enum { PERF_FLIP, PERF_WALL, PERF_FRAME, PERF_JPEG, PERF_SCALE, PERF_POST, PERF_BLUR, PERF_IDLE, PERF_N };
void gui_mark_dirty(void);                       /* something drawable changed: the next desktop frame must be a full redraw */
void gui_invalidate_rect(int x, int y, int w, int h);
void     perf_init(void);
uint64_t perf_tsc(void);
void     perf_add(int id, uint64_t cycles);
void     perf_report(void);
void     gui_bench(int n);
