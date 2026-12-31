#include "kernel.h"
#include "system.h"
#include "proc.h"

enum { SYS_EXIT = 0, SYS_WRITE = 1, SYS_TICKS = 2, SYS_SLEEP = 3,
       SYS_WIN_CREATE = 4, SYS_FILL_RECT = 5, SYS_DRAW_TEXT = 6, SYS_GET_EVENT = 7, SYS_TEXT_WIDTH = 8, SYS_FILL_ROUND = 12,
       SYS_FILE_WRITE = 9, SYS_FILE_READ = 10, SYS_FILE_LIST = 11,
       SYS_OPEN = 13, SYS_CLOSE = 14, SYS_READ = 15, SYS_WRITEFD = 16, SYS_LSEEK = 17, SYS_SBRK = 18, SYS_HW = 19, SYS_READDIR = 20,
       SYS_MMAP = 21, SYS_MUNMAP = 22, SYS_MPROTECT = 23, SYS_WALLPAPER = 24,
       SYS_DIR = 31, SYS_TRASH = 25, SYS_FSOP = 26, SYS_SVC = 27, SYS_NOTIFY = 28, SYS_LAUNCH = 29, SYS_ARG = 30, SYS_BLIT = 32 };

#define FILE_IO_MAX 65536u
static bool user_range_ok(uint64_t p, uint64_t len, bool write) {
#ifdef HOSTED
    (void)p; (void)len; (void)write; return true;   /* hosted build: apps share the desktop's address space */
#endif   /* write: the kernel will store into the range, so a PROT_READ mapping is not acceptable */
    if (p >= USER_BASE && p + len >= p && p + len <= USER_BASE + USER_SIZE) return true;   /* never trust a user pointer */
    return vmm_user_ok(p, len, write);                                                     /* ...or a mapped mmap() region */
}
/* length of a NUL-terminated user string (<= max), or -1 if it is not fully inside the user window */
static int user_str_len(uint64_t p, uint64_t max) {
    for (uint64_t i = 0; i <= max; i++) {
        if (!user_range_ok(p + i, 1, false)) return -1;
        if (((const char *)(uintptr_t)p)[i] == 0) return (int)i;
    }
    return -1;
}


/* ---- v8.8: structs handed to user mode (no kernel pointers inside) ---- */
typedef struct { int32_t state, devices; char name[48], reason[80]; } svc_user_t;
typedef struct { int32_t y, mo, d, h, m, s, wd, fmt24, tz_min, persisted; } clock_user_t;
static void fill_user(svc_user_t *u, svc_status_t s) {
    memset(u, 0, sizeof *u);
    u->state = s.state; u->devices = s.devices;
    for (int i = 0; i < 47 && s.name[i]; i++) u->name[i] = s.name[i];
    for (int i = 0; i < 79 && s.reason && s.reason[i]; i++) u->reason[i] = s.reason[i];
}
int fm_search(const char *root, const char *query, char *out, uint32_t cap);
int64_t tm_svc(uint64_t arg, uint64_t buf, bool (*range_ok)(uint64_t, uint64_t, bool));
static int64_t svc_query(uint64_t kind, uint64_t arg, uint64_t buf) {
    svc_user_t u; clock_user_t ck; svc_display_t dd; svc_storage_t st; clock_t_ c;
    switch (kind) {
    case 1: if (!user_range_ok(buf, sizeof u, true)) return -1; fill_user(&u, svc_ethernet()); memcpy((void *)(uintptr_t)buf, &u, sizeof u); return 0;
    case 2: if (!user_range_ok(buf, sizeof u, true)) return -1; fill_user(&u, svc_wifi()); memcpy((void *)(uintptr_t)buf, &u, sizeof u); return 0;
    case 3: if (!user_range_ok(buf, sizeof u, true)) return -1; fill_user(&u, svc_bluetooth()); memcpy((void *)(uintptr_t)buf, &u, sizeof u); return 0;
    case 4: if (!user_range_ok(buf, sizeof u, true)) return -1; fill_user(&u, svc_audio()); memcpy((void *)(uintptr_t)buf, &u, sizeof u); return 0;
    case 5: if (!user_range_ok(buf, sizeof u, true)) return -1; fill_user(&u, svc_usb()); memcpy((void *)(uintptr_t)buf, &u, sizeof u); return 0;
    case 6: { svc_battery_t b = svc_battery(); svc_status_t s; memset(&s, 0, sizeof s); s.state = b.state; s.reason = b.reason;
              if (!user_range_ok(buf, sizeof u, true)) return -1;
              fill_user(&u, s); u.devices = b.percent; memcpy((void *)(uintptr_t)buf, &u, sizeof u); return 0; }
    case 7: if (!user_range_ok(buf, sizeof dd, true) || !svc_display_info((int)arg, &dd)) return -1; memcpy((void *)(uintptr_t)buf, &dd, sizeof dd); return 0;
    case 8: if (!user_range_ok(buf, sizeof ck, true)) return -1;
            memset(&ck, 0, sizeof ck);
            if (clock_now(&c)) { ck.y = c.y; ck.mo = c.mo; ck.d = c.d; ck.h = c.h; ck.m = c.m; ck.s = c.s; ck.wd = c.wd; } else ck.y = 0;
            ck.fmt24 = pref_24h(); ck.tz_min = pref_tz_minutes(); ck.persisted = pref_persisted();
            memcpy((void *)(uintptr_t)buf, &ck, sizeof ck); return 0;
    case 9: pref_set_24h(arg != 0); return 0;
    case 10: pref_set_tz_minutes((int)(int32_t)arg); return 0;
    case 11: if (!user_range_ok(buf, sizeof st, true) || !svc_storage_info((int)arg, &st)) return -1; memcpy((void *)(uintptr_t)buf, &st, sizeof st); return 0;
    case 12: return svc_storage_count();
    case 13: { svc_rodisk_t rd; if (!user_range_ok(buf, sizeof rd, true) || !svc_rodisk_info((int)arg, &rd)) return -1; memcpy((void *)(uintptr_t)buf, &rd, sizeof rd); return 0; }
    case 14: {                                  /* scientific calculator engine (rust-backends/saar_calc), present only in builds that link it; buf = { char expr[128]; char res[96]; } */
        extern void *saar_calc_new(void) __attribute__((weak));
        extern int saar_calc_eval(void *, const char *, char *, unsigned long) __attribute__((weak));
        static void *calc_h; struct { char expr[128]; char res[96]; } *q = (void *)(uintptr_t)buf;
        if (!saar_calc_new || !saar_calc_eval) return -1;
        if (!user_range_ok(buf, 224, true)) return -1;
        if (!calc_h) calc_h = saar_calc_new();
        if (!calc_h) return -1;
        q->expr[127] = 0; q->res[0] = 0;
#ifndef HOSTED
        uint8_t fx[512] __attribute__((aligned(16))); __asm__ volatile("fxsave %0" : "=m"(fx));     /* Rust f64 code uses XMM; keep the caller's FPU state (IF is clear inside the handler) */
#endif
        int r = saar_calc_eval(calc_h, q->expr, q->res, sizeof q->res); q->res[95] = 0;
#ifndef HOSTED
        __asm__ volatile("fxrstor %0" :: "m"(fx));
#endif
        return r < 0 ? -r : 0;                 /* 0 ok, 1..8 = engine error code (res holds the message), -1 = no engine */
    }
    case 16: return tm_svc(arg, buf, user_range_ok);          /* task manager (rust-backends/saar_tm): see src/tm_bridge.c */
    case 15: {                                  /* file-manager engine (rust-backends/saar_fm): recursive glob/substring search; buf = { char root[64]; char query[32]; char out[1536]; } -> out = one path per line; returns count, -1 = no engine */
        struct { char root[64]; char query[32]; char out[1536]; } *q = (void *)(uintptr_t)buf;
        if (!user_range_ok(buf, sizeof *q, true)) return -1;
        q->root[63] = 0; q->query[31] = 0;
#ifndef HOSTED
        uint8_t fx[512] __attribute__((aligned(16))); __asm__ volatile("fxsave %0" : "=m"(fx));
#endif
        int r = fm_search(q->root, q->query, q->out, sizeof q->out);
#ifndef HOSTED
        __asm__ volatile("fxrstor %0" :: "m"(fx));
#endif
        return r;
    }
    default: return -1;
    }
}

/* ABI (int 0x80): rax = number, rbx rcx rdx rsi rdi = arguments, result in rax (-1 = error) */
void syscall_handler(regs_t *r) {
    uint64_t n = r->rax;
    int64_t ret = -1;
    proc_t *np = proc_cur(); bool nat = np && np->native;      /* v8.14: running as a scheduled desktop-app process */
    vfs_set_owner(nat ? np->pid : 0);
    if (n != SYS_TICKS && n != SYS_SLEEP && n != SYS_GET_EVENT && n != SYS_TEXT_WIDTH) gui_mark_dirty();   /* any other call may change what is on screen */
    switch (n) {
    case SYS_EXIT:
        if (nat) proc_exit((int)((r->rbx & 0xFF) << 8), (uint32_t)r->rbx);
        usermode_exit((uint32_t)r->rbx);
    case SYS_WRITE: {
        uint64_t buf = r->rbx, len = r->rcx;
        if (len > 512 || !user_range_ok(buf, len, false)) break;
        for (uint32_t i = 0; i < len; i++) kputc(((const char *)(uintptr_t)buf)[i]);
        ret = (int)len;
        break;
    }
    case SYS_TICKS:
        ret = (int64_t)timer_ticks();
        break;
    case SYS_SLEEP:
        if (nat) { proc_sleep_ms((uint32_t)r->rbx); ret = 0; break; }   /* other apps and the desktop run meanwhile */
        __asm__ volatile("sti");                  /* let the timer run while we wait */
        timer_sleep_ms((uint32_t)r->rbx);
        __asm__ volatile("cli");
        ret = 0;
        break;
    case SYS_WIN_CREATE:                          /* ebx = width, ecx = height, edx = title */
        if (user_str_len(r->rdx, 31) < 0) break;
        ret = gui_app_window_create((int)r->rbx, (int)r->rcx, (const char *)(uintptr_t)r->rdx);
        break;
    case SYS_FILL_RECT:                           /* ebx x, ecx y, edx w, esi h, edi colour */
        if (!gui_app_target(true)) break;
        gfx_rect((int)r->rbx, (int)r->rcx, (int)r->rdx, (int)r->rsi, (uint32_t)r->rdi & 0xFFFFFF);
        gui_app_target(false);
        ret = 0;
        break;
    case SYS_DRAW_TEXT:                           /* ebx x, ecx y, edx string, esi colour, edi font face 0..3 */
        if (user_str_len(r->rdx, 256) < 0 || r->rdi >= FONT_FACES || !gui_app_target(true)) break;
        gfx_text_aa((int)r->rbx, (int)r->rcx, (const char *)(uintptr_t)r->rdx, (uint32_t)r->rsi & 0xFFFFFF, (int)r->rdi);
        gui_app_target(false);
        ret = 0;
        break;
    case SYS_BLIT: {                              /* ebx x, ecx y, edx = (w << 16) | h (each 1..64), esi = straight-alpha ARGB pixels (w*h*4 bytes) */
        unsigned bw = (unsigned)(r->rdx >> 16) & 0xFFFF, bh = (unsigned)r->rdx & 0xFFFF;
        if (bw < 1 || bw > 64 || bh < 1 || bh > 64 || !user_range_ok(r->rsi, bw * bh * 4u, false) || !gui_app_target(true)) break;
        gfx_blit_argb((int)r->rbx, (int)r->rcx, (int)bw, (int)bh, (const uint32_t *)(uintptr_t)r->rsi);
        gui_app_target(false);
        ret = 0;
        break;
    }
    case SYS_TEXT_WIDTH:                          /* ebx string, ecx face -> width in 1/8 pixel units */
        if (user_str_len(r->rbx, 256) < 0 || r->rcx >= FONT_FACES) break;
        ret = gfx_text_width8((const char *)(uintptr_t)r->rbx, (int)r->rcx);
        break;
    case SYS_FILL_ROUND:                          /* ebx x, ecx y, edx w, esi h, edi = (radius << 24) | rgb */
        if (!gui_app_target(true)) break;
        gfx_rrect((int)r->rbx, (int)r->rcx, (int)r->rdx, (int)r->rsi, (int)((uint32_t)r->rdi >> 24), (uint32_t)r->rdi & 0xFFFFFF, 255, CORNER_ALL);
        gui_app_target(false);
        ret = 0;
        break;
    case SYS_GET_EVENT: {                         /* ebx = gui_event_t*, ecx = block */
        if (!user_range_ok(r->rbx, sizeof(gui_event_t), true) || !gui_active()) break;
        gui_event_t ev = { 0, 0, 0, 0 };
        if (!nat) __asm__ volatile("sti");
        bool got = gui_next_event(&ev, r->rcx != 0);
        if (!nat) __asm__ volatile("cli");
        memcpy((void *)(uintptr_t)r->rbx, &ev, sizeof(ev));
        ret = got ? ev.type : 0;
        break;
    }
    case SYS_FILE_WRITE:                          /* ebx name, ecx data, edx length */
        if (user_str_len(r->rbx, 31) < 0 || r->rdx > 65536 || !user_range_ok(r->rcx, r->rdx, false)) break;
        ret = fs_write((const char *)(uintptr_t)r->rbx, (const void *)(uintptr_t)r->rcx, (uint32_t)r->rdx);
        break;
    case SYS_FILE_READ:                           /* ebx name, ecx buffer, edx capacity -> bytes read */
        if (user_str_len(r->rbx, 31) < 0 || !user_range_ok(r->rcx, r->rdx, true)) break;
        ret = fs_read((const char *)(uintptr_t)r->rbx, (void *)(uintptr_t)r->rcx, (uint32_t)r->rdx);
        break;
    case SYS_FILE_LIST: {                         /* ebx index, ecx 32-byte name buffer -> file size */
        uint32_t size = 0;
        char name[32];
        if (!user_range_ok(r->rcx, 32, true) || fs_list((int)r->rbx, name, &size) < 0) break;
        memcpy((void *)(uintptr_t)r->rcx, name, 32);
        ret = (int)size;
        break;
    }
    case SYS_OPEN:                                /* ebx name, ecx flags -> fd */
        if (user_str_len(r->rbx, 31) < 0) break;
        ret = vfs_open((const char *)(uintptr_t)r->rbx, (int)r->rcx);
        break;
    case SYS_CLOSE:
        ret = vfs_close((int)r->rbx);
        break;
    case SYS_READ:                                /* ebx fd, ecx buf, edx count */
        if (r->rdx > FILE_IO_MAX || !user_range_ok(r->rcx, r->rdx, true)) break;
        ret = vfs_read((int)r->rbx, (void *)(uintptr_t)r->rcx, (uint32_t)r->rdx);
        break;
    case SYS_WRITEFD:                             /* ebx fd, ecx buf, edx count */
        if (r->rdx > FILE_IO_MAX || !user_range_ok(r->rcx, r->rdx, false)) break;
        ret = vfs_write((int)r->rbx, (const void *)(uintptr_t)r->rcx, (uint32_t)r->rdx);
        break;
    case SYS_LSEEK:                               /* ebx fd, ecx offset, edx whence */
        ret = vfs_lseek((int)r->rbx, (int)r->rcx, (int)r->rdx);
        break;
    case SYS_SBRK: {                              /* ebx = increment (signed) -> old break, or -1 */
        int64_t inc = (int32_t)r->rbx;
        uint64_t *bk = nat ? &np->grp->brk : &user_brk, lo = nat ? np->grp->brk_base : user_heap_base, hi = nat ? np->grp->brk_limit : user_heap_limit;
        int64_t nb = (int64_t)*bk + inc;
        if (nb < (int64_t)lo || nb > (int64_t)hi) break;
        ret = (int64_t)*bk;
        *bk = (uint64_t)nb;
        break;
    }
    case SYS_MMAP: {                              /* ebx length, ecx prot -> address (0 = fail) */
        uint64_t a = vmm_mmap(r->rbx, (int)r->rcx);
        ret = a ? (int64_t)a : -1;
        break;
    }
    case SYS_MUNMAP:                              /* ebx addr, ecx length */
        ret = vmm_munmap(r->rbx, r->rcx);
        break;
    case SYS_MPROTECT:                            /* ebx addr, ecx length, edx prot */
        ret = vmm_mprotect(r->rbx, r->rcx, (int)r->rdx);
        break;
    case SYS_WALLPAPER:                           /* rbx op: 0 count, 1 current, 2 set(rcx = index), 3 name(rcx = index, rdx = 32-byte buffer), 4 fit mode, 5 set fit mode(rcx: 0 Fill, 1 Fit, 2 Stretch) */
        if (r->rbx == 0) ret = wallpaper_count();
        else if (r->rbx == 1) ret = wallpaper_current();
        else if (r->rbx == 2) ret = wallpaper_set((int)r->rcx);
        else if (r->rbx == 4) ret = wallpaper_mode();
        else if (r->rbx == 5) ret = wallpaper_set_mode((int)r->rcx);
        else if (r->rbx == 3) {
            char nm[WALL_NAME_MAX];
            if (!user_range_ok(r->rdx, WALL_NAME_MAX, true) || !wallpaper_name((int)r->rcx, nm)) break;
            memcpy((void *)(uintptr_t)r->rdx, nm, WALL_NAME_MAX);
            ret = 0;
        }
        break;
    case SYS_TRASH: {                             /* rbx op, rcx arg (index or name), rdx buffer */
        switch (r->rbx) {
        case 0: ret = trash_count(); break;
        case 1: { trash_info_t ti; if (!user_range_ok(r->rdx, sizeof ti, true) || !trash_info((int)r->rcx, &ti)) break;
                  memcpy((void *)(uintptr_t)r->rdx, &ti, sizeof ti); ret = 0; break; }
        case 2: if (user_str_len(r->rcx, 31) < 0) break; ret = trash_move((const char *)(uintptr_t)r->rcx); break;
        case 3: ret = trash_restore((int)r->rcx); break;
        case 4: ret = trash_restore_all(); break;
        case 5: ret = trash_purge((int)r->rcx); break;
        case 6: ret = trash_empty(); break;
        case 7: ret = (int64_t)trash_bytes(); break;
        default: break;
        }
        break;
    }
    case SYS_FSOP:                                /* rbx op: 0 rename(rcx from, rdx to), 1 remove(rcx name), 2 ram usage (rcx = u32[2]) */
        if (r->rbx == 0) { if (user_str_len(r->rcx, 31) < 0 || user_str_len(r->rdx, 31) < 0) break;
                           ret = vfs_rename((const char *)(uintptr_t)r->rcx, (const char *)(uintptr_t)r->rdx); }
        else if (r->rbx == 1) { if (user_str_len(r->rcx, 31) < 0) break; ret = vfs_remove((const char *)(uintptr_t)r->rcx); }
        else if (r->rbx == 2) { uint32_t v[2]; if (!user_range_ok(r->rcx, 8, true)) break; vfs_ram_usage(&v[0], &v[1]); memcpy((void *)(uintptr_t)r->rcx, v, 8); ret = 0; }
        break;
    case SYS_SVC:                                 /* rbx kind, rcx arg, rdx buffer */
        ret = svc_query(r->rbx, r->rcx, r->rdx);
        break;
    case SYS_NOTIFY:                              /* rbx op: 0 post(rcx title, rdx body), 1 count, 2 get(rcx idx, rdx notif_t*), 3 dismiss(rcx), 4 clear */
        if (r->rbx == 0) { if (user_str_len(r->rcx, 39) < 0 || user_str_len(r->rdx, 79) < 0) break;
                           notify_post(gui_running_app(), (const char *)(uintptr_t)r->rcx, (const char *)(uintptr_t)r->rdx); ret = 0; }
        else if (r->rbx == 1) ret = notify_count();
        else if (r->rbx == 2) { notif_t nn; if (!user_range_ok(r->rdx, sizeof nn, true) || !notify_get((int)r->rcx, &nn)) break;
                                memcpy((void *)(uintptr_t)r->rdx, &nn, sizeof nn); ret = 0; }
        else if (r->rbx == 3) ret = notify_dismiss((int)r->rcx) ? 0 : -1;
        else if (r->rbx == 4) { notify_clear(); ret = 0; }
        break;
    case SYS_LAUNCH:                              /* rbx app name, rcx argument (0 = none): starts after this program exits */
        if (user_str_len(r->rbx, 15) < 0) break;
        if (r->rcx && user_str_len(r->rcx, 31) < 0) break;
        ret = gui_launch_request((const char *)(uintptr_t)r->rbx, r->rcx ? (const char *)(uintptr_t)r->rcx : "") ? 0 : -1;
        break;
    case SYS_ARG: {                               /* rbx 32-byte buffer <- the argument this app was launched with */
        if (!user_range_ok(r->rbx, 32, true)) break;
        char a[32]; memset(a, 0, 32);
        const char *src = gui_launch_arg();
        for (int i = 0; i < 31 && src[i]; i++) a[i] = src[i];
        memcpy((void *)(uintptr_t)r->rbx, a, 32); ret = 0; break;
    }
    case SYS_HW:                                  /* ebx op, ecx arg */
        ret = hw_control((uint32_t)r->rbx, (uint32_t)r->rcx);
        break;
    case SYS_READDIR: {                           /* ebx index, ecx 32-byte name buffer -> file size */
        uint32_t size = 0;
        char name[32];
        if (!user_range_ok(r->rcx, 32, true) || vfs_readdir((int)r->rbx, name, &size) < 0) break;
        memcpy((void *)(uintptr_t)r->rcx, name, 32);
        ret = (int)size;
        break;
    }
    case SYS_DIR: {                               /* rbx op, rcx path, rdx index, rsi vfs_dirent_t* */
        static const char empty_path[1] = "";
        bool nopath = r->rbx == 8 || r->rbx == 9 || r->rbx == 10 || r->rbx == 11 || r->rbx == 12;
        if (!nopath && user_str_len(r->rcx, 31) < 0) break;
        const char *path = nopath ? empty_path : (const char *)(uintptr_t)r->rcx;
        if (r->rbx == 0) ret = vfs_mkdir(path);
        else if (r->rbx == 1) ret = vfs_rmdir(path);
        else if (r->rbx >= 4 && r->rbx <= 13) {          /* v8.12: 4 copy(rcx from, rsi to, rdx overwrite) 5 move(rcx,rsi) 6 remove tree(rcx)
                                                           7 tree stat(rcx, rsi out) 8 last error 9 error text(rsi 64B) 10 fs info(rsi) 11 fsck(rsi)
                                                           12 zip create(rcx = n*32B paths, rdx n, rsi zip path) 13 zip extract(rcx zip, rsi dest, rdx u32[2] out) */
            uint64_t op = r->rbx;
            if (op == 4 || op == 5) {
                if (user_str_len(r->rsi, 31) < 0) break;
                const char *to = (const char *)(uintptr_t)r->rsi;
                ret = op == 5 ? vfs_move(path, to) : (r->rdx ? vfs_copy_file(path, to, true) : vfs_copy(path, to));
            } else if (op == 6) ret = vfs_remove_tree(path);
            else if (op == 7) { vfs_tree_t t; if (!user_range_ok(r->rsi, sizeof t, true)) break; ret = vfs_tree_stat(path, &t); memcpy((void *)(uintptr_t)r->rsi, &t, sizeof t); }
            else if (op == 8) { ret = vfs_last_error(); }
            else if (op == 9) { if (!user_range_ok(r->rsi, 64, true)) break; const char *m = fs_strerror((int)r->rdx); char b[64]; memset(b, 0, 64); for (int i = 0; i < 63 && m[i]; i++) b[i] = m[i]; memcpy((void *)(uintptr_t)r->rsi, b, 64); ret = 0; }
            else if (op == 10) { fs_info_t in; if (!user_range_ok(r->rsi, sizeof in, true)) break; fs_info(&in); memcpy((void *)(uintptr_t)r->rsi, &in, sizeof in); ret = 0; }
            else if (op == 11) { fs_check_t c; if (!user_range_ok(r->rsi, sizeof c, true)) break; ret = fs_check(&c); memcpy((void *)(uintptr_t)r->rsi, &c, sizeof c); }
            else if (op == 12) {
                uint64_t npaths = r->rdx; if (npaths < 1 || npaths > 24 || !user_range_ok(r->rcx, npaths * 32, false) || user_str_len(r->rsi, 31) < 0) break;
                char pa[24][32]; memcpy(pa, (const void *)(uintptr_t)r->rcx, npaths * 32);
                for (uint64_t i = 0; i < npaths; i++) pa[i][31] = 0;
                ret = zip_create((const char (*)[32])pa, (int)npaths, (const char *)(uintptr_t)r->rsi);
            } else if (op == 13) {
                uint32_t o[2] = { 0, 0 }; if (!user_range_ok(r->rdx, 8, true) || user_str_len(r->rsi, 31) < 0) break;
                ret = zip_extract(path, (const char *)(uintptr_t)r->rsi, &o[0], &o[1]); memcpy((void *)(uintptr_t)r->rdx, o, 8);
            }
        }
        else if (r->rbx == 2 || r->rbx == 3) {
            vfs_dirent_t d;
            if (!user_range_ok(r->rsi, sizeof d, true)) break;
            if (r->rbx == 2) ret = vfs_readdir_path(path, (int)r->rdx, &d);
            else {
                bool is_dir = false; uint32_t size = 0;
                ret = vfs_stat(path, &size, &is_dir);
                if (ret == 0) { memset(&d, 0, sizeof d); size_t plen = strlen(path); if (plen > 31) plen = 31; memcpy(d.name, path, plen); d.size = size; d.flags = is_dir ? 1u : 0u; }
            }
            if (ret == 0) memcpy((void *)(uintptr_t)r->rsi, &d, sizeof d);
        }
        break;
    }
    default:
        break;
    }
    vfs_set_owner(0);
    r->rax = (uint64_t)ret;
}
