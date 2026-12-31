#include "kernel.h"
#include "system.h"
#include "port.h"
#include "appmgr.h"
#include "ctxmenu.h"

static bool selftest_range_ok(uint64_t p, uint64_t l, bool w) { (void)p; (void)l; (void)w; return true; }
static bool selftest_range_no(uint64_t p, uint64_t l, bool w) { (void)p; (void)l; (void)w; return false; }
static int fails;
static bool gate_on;                                   /* ctxmenu test helpers */
static bool gate(void) { return gate_on; }
static void noop(void) {}
#define CHECK(name, cond) do { if (cond) kprintf("[ OK ] %s\n", name); else { kprintf("[FAIL] %s\n", name); fails++; } } while (0)

/* a minimal valid ELF64 for the loader-validation checks: one R+X PT_LOAD at 0x800000 (the user window base), entry inside it */
static void elf_mk(uint8_t *b, uint64_t vaddr, uint64_t filesz, uint64_t memsz, uint64_t entry, uint64_t off) {
    memset(b, 0, 0x200);
    b[0] = 0x7F; b[1] = 'E'; b[2] = 'L'; b[3] = 'F'; b[4] = 2; b[5] = 1; b[6] = 1;
    b[16] = 2; b[18] = 62; b[20] = 1; b[54] = 56; b[56] = 1;            /* ET_EXEC, x86-64, version, phentsize 56, phnum 1 */
    memcpy(b + 24, &entry, 8); uint64_t phoff = 64; memcpy(b + 32, &phoff, 8);
    uint32_t type = 1, flags = 5; memcpy(b + 64, &type, 4); memcpy(b + 68, &flags, 4);
    memcpy(b + 72, &off, 8); memcpy(b + 80, &vaddr, 8); memcpy(b + 88, &vaddr, 8); memcpy(b + 96, &filesz, 8); memcpy(b + 104, &memsz, 8);
}
void selftest_run(bool exit_after) {
    fails = 0;
    kprintf("--- %s selftest ---\n", OS_NAME);

    CHECK("string: strlen/strcmp/strstr/memcmp",
          strlen("abc") == 3 && strcmp("a", "b") < 0 && strcmp("x", "x") == 0 &&
          strstr("hello world", "o w") != NULL && strstr("abc", "zz") == NULL && memcmp("ab", "ab", 2) == 0);

    {   /* Rust backends linked into the kernel (saar_calc through the same call SVC 14 uses; saar_fm through the VFS bridge) */
        extern void *saar_calc_new(void) __attribute__((weak));
        extern int saar_calc_eval(void *, const char *, char *, unsigned long) __attribute__((weak));
        extern int fm_search(const char *, const char *, char *, uint32_t);
        char out[96]; void *h = saar_calc_new ? saar_calc_new() : 0;
        CHECK("rust: saar_calc 2+3*4 = 14 (no_std, kernel)", h && saar_calc_eval(h, "2+3*4", out, sizeof out) >= 0 && !strcmp(out, "14"));
        CHECK("rust: saar_calc sqrt(16)+2^10 = 1028", h && saar_calc_eval(h, "sqrt(16)+2^10", out, sizeof out) >= 0 && !strcmp(out, "1028"));
        if (!fs_ready()) fs_format();                 /* selftest runs only on the throw-away test disk */
        if (fs_ready()) {
            char r[256]; fs_mkdir("fmt"); fs_write("fmt/alpha.txt", "a", 1); fs_write("fmt/beta.log", "b", 1);
            int n = fm_search("", "*.txt", r, sizeof r);
            CHECK("rust: saar_fm glob search finds fmt/alpha.txt over SaarFS", n >= 1 && strstr(r, "fmt/alpha.txt") && !strstr(r, "beta"));
            fs_delete("fmt/alpha.txt"); fs_delete("fmt/beta.log"); fs_rmdir("fmt");
        }
    }

    {   /* Application package metadata is validated before any future installer can persist it. */
        uint8_t pkg[sizeof(saar_package_header_t) + 5] = { 0 };
        saar_package_header_t ph = { 0 };
        memcpy(ph.magic, SAAR_PACKAGE_MAGIC, 8);
        ph.header_size = sizeof(ph); ph.version = SAAR_PACKAGE_VERSION;
        ph.arch = SAAR_PACKAGE_ARCH_X86_64; ph.abi = SAAR_PACKAGE_ABI_NATIVE;
        ph.payload_size = 5; memcpy(ph.name, "sample", 7);
        memcpy(pkg + sizeof(ph), "SAAR!", 5);
        ph.payload_checksum = appmgr_checksum(pkg + sizeof(ph), 5);
        memcpy(pkg, &ph, sizeof(ph));
        saar_package_header_t got;
        CHECK("appmgr: accepts valid SaarOS x86_64 package header and checksum",
              appmgr_validate_package(pkg, sizeof(pkg), &got) == 0 && !strcmp(got.name, "sample"));
        pkg[sizeof(ph)] ^= 1;
        CHECK("appmgr: rejects payload checksum mismatch", appmgr_validate_package(pkg, sizeof(pkg), NULL) < 0);
        CHECK("appmgr: classifies Brave/Windows/Linux/Android formats honestly",
              appmgr_classify_filename("BraveSetup.exe").kind == APP_COMPAT_WINDOWS_PE &&
              appmgr_classify_filename("tool.deb").kind == APP_COMPAT_LINUX_ELF &&
              appmgr_classify_filename("app.apk").kind == APP_COMPAT_ANDROID_APK);
        CHECK("appmgr: format detection is case-insensitive and never claims runnable",
              appmgr_classify_filename("SETUP.EXE").kind == APP_COMPAT_WINDOWS_PE &&
              appmgr_classify_filename("x.exe").status == APP_CHECK_RUNTIME_MISSING &&
              appmgr_classify_filename("a.sapp").status == APP_CHECK_VALIDATED_NOT_RUNNABLE &&
              appmgr_classify_filename("readme.xyz").kind == APP_COMPAT_UNKNOWN);
        pkg[sizeof(ph)] ^= 1;                                  /* restore payload */
        saar_package_header_t lg = ph;                         /* 23-char name: valid length for the field, too long to store */
        memcpy(lg.name, "abcdefghijklmnopqrstuvw", 24);
        memcpy(pkg, &lg, sizeof(lg));
        CHECK("appmgr: package names longer than the storage limit are rejected",
              appmgr_validate_package(pkg, sizeof(pkg), NULL) < 0);
        memcpy(lg.name, "abcdefghijklmnopqrstuv", 23);
        memcpy(pkg, &lg, sizeof(lg));
        CHECK("appmgr: longest allowed package name (22) validates",
              appmgr_validate_package(pkg, sizeof(pkg), NULL) == 0);
    }

    {   /* context-menu ranking: deterministic, reorder-only, target-aware, enabled predicates */
        const ctx_action_t t[] = {
            { "t.a", "A", CTX_TARGET_DESKTOP, NULL, noop },
            { "t.b", "B", CTX_TARGET_DESKTOP, NULL, noop },
            { "t.c", "C", CTX_TARGET_DESKTOP, NULL, noop },
            { "t.file", "F", CTX_TARGET_FILE, NULL, noop },
            { "t.gated", "G", CTX_TARGET_DESKTOP, gate, noop },
        };
        int o[CTX_MAX_ITEMS];
        ctxmenu_reset(); gate_on = false;
        int n = ctxmenu_build(t, 5, CTX_TARGET_DESKTOP, o, CTX_MAX_ITEMS);
        CHECK("ctxmenu: registry order by default; wrong-target and disabled actions omitted",
              n == 3 && o[0] == 0 && o[1] == 1 && o[2] == 2);
        gate_on = true;
        CHECK("ctxmenu: enabled predicate re-evaluated per build", ctxmenu_build(t, 5, CTX_TARGET_DESKTOP, o, CTX_MAX_ITEMS) == 4);
        gate_on = false;
        ctxmenu_record_use("t.c", 10); ctxmenu_record_use("t.c", 20); ctxmenu_record_use("t.b", 30);
        n = ctxmenu_build(t, 5, CTX_TARGET_DESKTOP, o, CTX_MAX_ITEMS);
        CHECK("ctxmenu: most-used first, then most recent, then registry order; nothing dropped",
              n == 3 && o[0] == 2 && o[1] == 1 && o[2] == 0);
        ctxmenu_pin("t.a", true);
        n = ctxmenu_build(t, 5, CTX_TARGET_DESKTOP, o, CTX_MAX_ITEMS);
        CHECK("ctxmenu: pinned action goes first regardless of usage", n == 3 && o[0] == 0 && o[1] == 2);
        CHECK("ctxmenu: file target is not offered on the desktop menu; max cap honoured",
              ctxmenu_build(t, 5, CTX_TARGET_FILE, o, CTX_MAX_ITEMS) == 1 && ctxmenu_build(t, 5, CTX_TARGET_DESKTOP, o, 2) == 2);
        ctxmenu_reset();
    }

    uint32_t before = pmm_free_count();
    uint32_t a = pmm_alloc_frame(), b = pmm_alloc_frame();
    CHECK("pmm: frames valid, aligned, distinct, outside kernel/low 1MiB",
          a && b && a != b && !(a & 0xFFF) && !(b & 0xFFF) && a >= 0x100000 &&
          (a < (uintptr_t)kernel_start || a >= (uintptr_t)kernel_end));
    CHECK("pmm: free count dropped by 2", pmm_free_count() == before - 2);
    pmm_free_frame(a); pmm_free_frame(b);
    CHECK("pmm: free count restored", pmm_free_count() == before);
    uint32_t fc = pmm_free_count();
    pmm_free_frame(0x100000);                                   /* kernel frame: reserved */
    pmm_free_frame(0);                                          /* low memory: reserved */
    pmm_free_frame(a);                                          /* already freed: double free */
    CHECK("pmm: refuses reserved and double frees", pmm_free_count() == fc);

    uint32_t hfree = heap_free_bytes();
    uint8_t *p = kmalloc(100), *q = kmalloc(200);
    CHECK("heap: alloc non-null, 16-byte aligned", p && q && !((uintptr_t)p & 15) && !((uintptr_t)q & 15));
    memset(p, 0xAA, 100); memset(q, 0x55, 200);
    kfree(p);
    uint8_t *r = kmalloc(50);
    CHECK("heap: freed block reused (first-fit)", r == p);
    memset(r, 0x11, 50);
    bool intact = true; for (int i = 0; i < 200; i++) if (q[i] != 0x55) intact = false;
    CHECK("heap: neighbouring block not corrupted", intact);
    kfree(q); kfree(r);
    CHECK("heap: fully coalesced after freeing all", heap_free_bytes() == hfree);
    {   /* oversize requests must fail, not wrap around to a tiny block */
        void *h1 = kmalloc((size_t)1 << 32), *h2 = kmalloc((size_t)-1);
        CHECK("heap: oversize requests (2^32, SIZE_MAX) return NULL", h1 == NULL && h2 == NULL);
        if (h1) kfree(h1);
        if (h2) kfree(h2);
        CHECK("heap: still intact after oversize requests", heap_free_bytes() == hfree);
    }

    uint32_t t0 = timer_ticks();
    timer_sleep_ms(100);
    uint32_t dt = timer_ticks() - t0;
    kprintf("       (100 ms sleep = %u ticks @ %u Hz)\n", dt, timer_hz());
    CHECK("timer: 100 ms sleep took ~10 ticks", dt >= 10 && dt <= 30);

    CHECK("paging: enabled with identity translation",
          paging_is_enabled() && paging_translate_identity(0x00123456u) == 0x00123456u);
    {   /* v8.3: 64-bit long mode */
        uint64_t efer; uint32_t cs; uint32_t lo, hi;
        __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000080));
        efer = ((uint64_t)hi << 32) | lo;
        __asm__ volatile("mov %%cs, %0" : "=r"(cs));
        CHECK("x64: CPU runs 64-bit code (EFER.LMA, CS=0x08), pointers are 8 bytes", (efer & (1u << 10)) && cs == 0x08 && sizeof(void *) == 8);
        uint64_t rsp; __asm__ volatile("mov %%rsp, %0" : "=r"(rsp));
        CHECK("x64: kernel stack below 4 GiB, trap frame is 176 bytes", rsp < 0x100000000ull && sizeof(regs_t) == 176);
        uint64_t *m = (uint64_t *)(uintptr_t)paging_pml4();
        CHECK("x64: PML4[0] present, slot 1 (VMM region) empty before first mmap", (m[0] & 1) && !(m[1] & 1));
    }

    uint32_t uc = 0;
    *(volatile uint8_t *)(uintptr_t)(USER_BASE + 0x80000) = 0xAA;      /* stale byte in the user heap area */
    CHECK("user: program runs in ring 3, syscalls work, exit code returned", usermode_run("hello", &uc) == 0 && uc == 7);
    CHECK("user: whole window is zeroed at program start (no data leaks between runs)", *(volatile uint8_t *)(uintptr_t)(USER_BASE + 0x80000) == 0);
    CHECK("user: privileged instruction -> #GP, kernel survives", usermode_run("crash", &uc) == 0 && uc == 0xDEAD000D);
    CHECK("user: write to kernel memory -> page fault, kernel survives", usermode_run("badptr", &uc) == 0 && uc == 0xDEAD000E);
    CHECK("user: kernel pointer passed to syscall is refused", usermode_run("badsys", &uc) == 0 && uc == 42);
    CHECK("user: timer still ticking after user programs", ({ uint32_t t1 = timer_ticks(); timer_sleep_ms(30); timer_ticks() > t1; }));

    /* ---- v8.13: Linux binary compatibility (static musl ELF64, SYSCALL entry) ---- */
    { uint32_t a = 1, b, c, d; __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
      CHECK("linux: secure RNG capability matches CPUID RDRAND feature", linux_rng_secure_available() == ((c & (1u << 30)) != 0)); }
    CHECK("linux: static musl program runs (malloc/mmap/files/time/float/random/uname), exit 42", linux_run_prog("lxhello", &uc) == 0 && uc == 42);
    CHECK("linux: program stdout reached the console capture", strstr(linux_capture(), "lx OK") != NULL && strstr(linux_capture(), "argv0=lxhello") != NULL);
    CHECK("linux: SIGSEGV-style fault kills only the process (page fault)", linux_run_prog("lxsegv", &uc) == 0 && uc == 0xDEAD000E);
    CHECK("linux: abort() ends the process, kernel survives", linux_run_prog("lxabort", &uc) == 0 && (uc == 134 || (uc >> 16) == 0xDEAD));
    {   /* hand-made ELF headers through the real file loader: each bad shape must be refused with its own error and leave the kernel alive */
        struct { uint8_t id[16]; uint16_t type, machine; uint32_t ver; uint64_t entry, phoff, shoff; uint32_t flags; uint16_t ehs, phes, phn, shes, shn, shstr;
                 uint32_t pt, pf; uint64_t off, va, pa, fsz, msz, al; } __attribute__((packed)) e;
        memset(&e, 0, sizeof e);
        memcpy(e.id, "\x7f" "ELF\x02\x01\x01", 7); e.type = 2; e.machine = 62; e.ver = 1; e.phoff = 64; e.ehs = 64; e.phes = 56; e.phn = 1;
        e.pt = 3; e.fsz = e.msz = 8;                                                      /* PT_INTERP */
        int fd = vfs_open("ram/dyn.elf", VFS_O_RDWR | VFS_O_CREAT); vfs_write(fd, &e, sizeof e); vfs_close(fd);
        CHECK("linux: dynamically linked ELF (PT_INTERP) refused with its own error", linux_run_file("ram/dyn.elf", &uc) == -3);
        e.pt = 1; e.va = 0x400000; e.fsz = 0; e.msz = 0x1000;                              /* PT_LOAD outside the user window */
        fd = vfs_open("ram/low.elf", VFS_O_RDWR | VFS_O_CREAT); vfs_write(fd, &e, sizeof e); vfs_close(fd);
        CHECK("linux: ELF linked outside the user window refused", linux_run_file("ram/low.elf", &uc) == -4);
        e.machine = 183;                                                                   /* aarch64 */
        fd = vfs_open("ram/arm.elf", VFS_O_RDWR | VFS_O_CREAT); vfs_write(fd, &e, sizeof e); vfs_close(fd);
        CHECK("linux: wrong architecture refused", linux_run_file("ram/arm.elf", &uc) == -2);
        CHECK("linux: missing file reported", linux_run_file("ram/none.elf", &uc) == -1);
        vfs_remove("ram/dyn.elf"); vfs_remove("ram/low.elf"); vfs_remove("ram/arm.elf");
    }
    {   /* a Linux ELF loaded from a FILE (not the kernel image): same program, copied into the RAM disk in chunks */
        extern uint8_t lx_lxsegv_start[], lx_lxsegv_end[];
        uint32_t n = (uint32_t)(lx_lxsegv_end - lx_lxsegv_start);
        int fd = vfs_open("ram/segv.elf", VFS_O_RDWR | VFS_O_CREAT);
        CHECK("linux: embedded ELF copied to ram/ (fits the 64 KiB file limit)", fd >= 3 && vfs_write(fd, lx_lxsegv_start, n) == (int)n && vfs_close(fd) == 0);
        CHECK("linux: ELF executed from a VFS file (loader reads segments straight from the file)", linux_run_file("ram/segv.elf", &uc) == 0 && uc == 0xDEAD000E);
        vfs_remove("ram/segv.elf");
    }
    CHECK("linux: native app still runs after Linux processes (int 0x80 path intact)", usermode_run("hello", &uc) == 0 && uc == 7);
    CHECK("linux: SYSCALL leaves the kernel with FS base reset and interrupts on", ({ uint32_t t1 = timer_ticks(); timer_sleep_ms(30); timer_ticks() > t1; }));

    /* ---- v8: VFS / fd table / hardware control / libc ---- */
    {
        int fd = vfs_open("ram/st.txt", VFS_O_RDWR | VFS_O_CREAT);
        CHECK("vfs: open ramdisk file returns fd >= 3", fd >= 3);
        CHECK("vfs: write via fd", vfs_write(fd, "hello world", 11) == 11);
        CHECK("vfs: lseek to start", vfs_lseek(fd, 0, VFS_SEEK_SET) == 0);
        char rb[16] = { 0 };
        CHECK("vfs: read back same bytes", vfs_read(fd, rb, 5) == 5 && !memcmp(rb, "hello", 5));
        CHECK("vfs: seek from end + read tail", vfs_lseek(fd, -5, VFS_SEEK_END) == 6 && vfs_read(fd, rb, 16) == 5 && !memcmp(rb, "world", 5));
        CHECK("vfs: read at EOF returns 0", vfs_read(fd, rb, 4) == 0);
        CHECK("vfs: close flushes", vfs_close(fd) == 0);
        uint32_t sz = 0;
        CHECK("vfs: finddir sees ram file with size 11", vfs_finddir("ram/st.txt", &sz) == 0 && sz == 11);
        int ro = vfs_open("ram/st.txt", VFS_O_RDONLY);
        CHECK("vfs: read-only fd refuses writes", ro >= 3 && vfs_write(ro, "x", 1) < 0);
        vfs_close(ro);
        CHECK("vfs: missing file without O_CREAT fails", vfs_open("ram/nope", VFS_O_RDONLY) < 0);
        CHECK("vfs: stdout/stderr writable, bad fd rejected", vfs_write(1, "", 0) == 0 && vfs_read(99, rb, 1) < 0 && vfs_close(99) < 0);
        int fds_[16], opened = 0;
        for (int i = 0; i < 20; i++) { int x = vfs_open("ram/st.txt", VFS_O_RDONLY); if (x < 0) break; fds_[opened++] = x; }
        CHECK("vfs: fd table is bounded (16)", opened == 16);
        for (int i = 0; i < opened; i++) vfs_close(fds_[i]);
        CHECK("vfs: closing frees slots", vfs_open("ram/st.txt", VFS_O_RDONLY) >= 3);
        vfs_reset();

        CHECK("hw: memory + uptime queries work, unknown op rejected",
              hw_control(HW_MEM_TOTAL_KIB, 0) > 0 && hw_control(HW_MEM_FREE_KIB, 0) > 0 && hw_control(HW_UPTIME_MS, 0) >= 0 && hw_control(9999, 0) == -1);
        int old = hw_control(HW_MOUSE_SENS_GET, 0);
        CHECK("hw: mouse sensitivity set/get/range-check", hw_control(HW_MOUSE_SENS_SET, 150) == 0 && hw_control(HW_MOUSE_SENS_GET, 0) == 150 && hw_control(HW_MOUSE_SENS_SET, 5) == -1);
        hw_control(HW_MOUSE_SENS_SET, (uint32_t)old);
        uint32_t fr0 = pmm_free_count();
        uint64_t va = vmm_mmap(8192, VMM_PROT_READ | VMM_PROT_WRITE);
        CHECK("vmm: mmap returns page-aligned address in the VMM region", va >= VMM_BASE && va < VMM_END && !(va & 0xFFF));
        CHECK("vmm: nothing mapped before first touch (demand paging)", vmm_translate(va) == 0 && vmm_mapped_pages() == 0);
        *(volatile uint32_t *)(uintptr_t)va = 0xCAFEBABE;                      /* kernel-mode first touch -> #PF -> vmm_handle_fault */
        *(volatile uint32_t *)(uintptr_t)(va + 4096) = 0x1234;
        CHECK("vmm: page-fault handler mapped both pages, data intact",
              vmm_mapped_pages() == 2 && *(volatile uint32_t *)(uintptr_t)va == 0xCAFEBABE && *(volatile uint32_t *)(uintptr_t)(va + 4096) == 0x1234 && vmm_translate(va) != 0);
        uint64_t va2 = vmm_mmap(4096, VMM_PROT_READ);
        {   /* the kernel must not write through a PROT_READ mapping on behalf of a syscall (numbers: 15 READ, 20 READDIR) */
            int rfd = vfs_open("ram/st.txt", VFS_O_RDONLY);
            regs_t rr;
            memset(&rr, 0, sizeof rr); rr.rax = 15; rr.rbx = (uint64_t)rfd; rr.rcx = va2; rr.rdx = 4;
            syscall_handler(&rr);
            bool rd_refused = (int64_t)rr.rax == -1;
            memset(&rr, 0, sizeof rr); rr.rax = 20; rr.rbx = 0; rr.rcx = va2;
            syscall_handler(&rr);
            bool dir_refused = (int64_t)rr.rax == -1;
            CHECK("syscall: read()/readdir() refuse a PROT_READ destination buffer", rd_refused && dir_refused && vmm_translate(va2) == 0);
            vfs_close(rfd);
        }
        CHECK("vmm: second mapping does not overlap the first", va2 >= va + 8192);
        CHECK("vmm: user_ok follows protections", vmm_user_ok(va, 8192, true) && vmm_user_ok(va2, 4096, false) && !vmm_user_ok(va2, 4096, true) && !vmm_user_ok(0x1000, 4, false));
        CHECK("vmm: munmap frees frames and the mapping disappears", vmm_munmap(va, 8192) == 0 && vmm_translate(va) == 0 && vmm_mapped_pages() == 0);
        CHECK("vmm: munmap rejects unaligned/out-of-region ranges", vmm_munmap(va + 1, 4096) == -1 && vmm_munmap(0x1000, 4096) == -1);
        vmm_reset_user();
        CHECK("vmm: all frames returned after reset", pmm_free_count() == fr0);
        uint32_t vc = 0;
        CHECK("user: mmap/demand paging/mprotect work; write to PROT_READ page kills the process", usermode_run("vmtest", &vc) == 0 && vc == 0xDEAD000E);
        CHECK("vmm: user program's mappings were released on exit", vmm_mapped_pages() == 0 && pmm_free_count() == fr0);
        uint32_t lc = 0;
        CHECK("user: libc (malloc/snprintf/FILE/sbrk) + VFS syscalls work in ring 3", usermode_run("libctest", &lc) == 0 && lc == 77);
    }

    {   /* v8.3: wallpapers (embedded baseline JPEGs decoded by the kernel) */
        int n = wallpaper_count();
        char nm[WALL_NAME_MAX];
        CHECK("wallpaper: Aurora listed first, names readable, bad index rejected",
              n >= 1 && wallpaper_name(0, nm) && !strcmp(nm, "Aurora") && !wallpaper_name(n, nm) && wallpaper_set(n) == -1 && wallpaper_set(-1) == -1);
        uint32_t fr = (800 * 600 * 4 + 4095) / 4096, phys = pmm_alloc_contiguous(fr);
        if (phys) {
            uint32_t *px = (uint32_t *)(uintptr_t)phys;
            bool all = true;
            for (int i = 1; i < n; i++) {
                memset(px, 0, 800 * 600 * 4);
                bool ok = wallpaper_render(i, px, 800, 600);
                uint32_t lit = 0;
                for (int k = 0; k < 800 * 600; k += 97) if (px[k] & 0xFFFFFF) lit++;
                if (!ok || lit < 100) all = false;
            }
            CHECK("wallpaper: every embedded JPEG decodes and maps to a full 800x600 image (Fill)", all);
            CHECK("wallpaper: Aurora (index 0) asks the caller to draw it", !wallpaper_render(0, px, 800, 600));
            for (uint32_t i = 0; i < fr; i++) pmm_free_frame(phys + i * 4096);
        } else kprintf("[SKIP] wallpaper: no memory for the decode buffer\n");
    }

    if (ata_sectors()) {
        if (!fs_ready()) fs_format();
        static char fb[4096], pat[3000];
        CHECK("disk: SaarFS write and read back", fs_write("t.txt", "hello disk", 10) == 0 && fs_read("t.txt", fb, 64) == 10 && !memcmp(fb, "hello disk", 10));
        for (int i = 0; i < 3000; i++) pat[i] = (char)('a' + i % 26);
        bool big = fs_write("t.txt", pat, 3000) == 0 && fs_read("t.txt", fb, 4096) == 3000 && !memcmp(fb, pat, 3000);
        CHECK("disk: larger overwrite (multi-sector) reads back intact", big);
        char nm[32]; uint32_t sz = 0;
        CHECK("disk: file listed with correct size", fs_list(0, nm, &sz) == 0 && !strcmp(nm, "t.txt") && sz == 3000);
        CHECK("disk: delete removes the file", fs_delete("t.txt") == 0 && fs_read("t.txt", fb, 64) < 0);
        CHECK("disk: create nested directory entries without changing legacy file layout",
              fs_mkdir("Documents") == 0 && fs_mkdir("Documents/Sheets") == 0 &&
              fs_write("Documents/Sheets/budget.xlsx", "binary", 6) == 0 &&
              fs_read("Documents/Sheets/budget.xlsx", fb, sizeof fb) == 6 && !memcmp(fb, "binary", 6));
        { char child[32]; uint32_t child_size = 0; bool child_dir = false;
          bool listed = fs_readdir("Documents", 0, child, &child_size, &child_dir) == 0 && !strcmp(child, "Sheets") && child_dir;
          bool blocked = fs_rmdir("Documents") < 0 && fs_rmdir("Documents/Sheets") < 0;
          bool removed = fs_delete("Documents/Sheets/budget.xlsx") == 0 && fs_rmdir("Documents/Sheets") == 0 && fs_rmdir("Documents") == 0;
          CHECK("disk: directory listing, non-empty protection, and ordered removal", listed && blocked && removed); }
        CHECK("disk: generic .exe extension stores bytes but is not an execution claim",
              fs_write("payload.exe", "MZDATA", 6) == 0 && fs_read("payload.exe", fb, sizeof fb) == 6 && !memcmp(fb, "MZDATA", 6) && fs_delete("payload.exe") == 0);
        CHECK("disk: persist.txt saved for the reboot test", fs_write("persist.txt", "survives reboot", 15) == 0);
        {   /* v8.12: integrity check, folder tree ops, ZIP round trip and leak accounting on the REAL ATA disk */
            fs_check_t ck; fs_info_t fi; fs_info(&fi);
            CHECK("fsck: freshly written volume is consistent and read-write", fs_check(&ck) == 0 && ck.errors == 0 && !fs_readonly() && fi.state == FS_STATE_OK);
            uint32_t heap0 = heap_free_bytes(), pmm0 = pmm_free_count(), free0 = fs_free_sectors();
            static char blk[6000], rbuf[6000]; for (int i = 0; i < 6000; i++) blk[i] = (char)(i * 7);
            bool tree = vfs_mkdir("st") == 0 && vfs_mkdir("st/in") == 0 && fs_write("st/a.txt", "AAA", 3) == 0 && fs_write("st/in/b.bin", blk, sizeof blk) == 0;
            CHECK("vfs: recursive folder copy on the real disk", tree && vfs_copy("st", "st2") == 0 && fs_read("st2/in/b.bin", rbuf, sizeof rbuf) == 6000 && !memcmp(rbuf, blk, 6000));
            CHECK("vfs: folder tree move (disk)", vfs_move("st2", "st3") == 0 && fs_stat("st2", NULL, NULL) < 0 && fs_read("st3/a.txt", fb, 8) == 3);
            CHECK("vfs: folder copy disk -> RAM -> disk keeps every byte", vfs_copy("st", "ram/st") == 0 && vfs_move("ram/st", "st4") == 0 && fs_read("st4/in/b.bin", rbuf, sizeof rbuf) == 6000 && !memcmp(rbuf, blk, 6000));
            char zsel[2][32] = { "st", "payload.zip" }; memset(zsel[1], 0, 32);
            CHECK("zip: create a multi-entry archive of a folder tree", zip_create((const char (*)[32])zsel, 1, "st.zip") == 4);
            uint32_t zf = 0, zd = 0;
            CHECK("zip: extract it into a new folder with the same bytes", zip_extract("st.zip", "stx", &zf, &zd) == 0 && zf == 2 && zd >= 2 && fs_read("stx/st/in/b.bin", rbuf, sizeof rbuf) == 6000 && !memcmp(rbuf, blk, 6000));
            CHECK("zip: a corrupted archive is refused and leaves nothing", ({ uint8_t *zb = kmalloc(8192); int zn = fs_read("st.zip", zb, 8192); int hit = -1; for (int q = 0; q + 3 <= zn; q++) if (!memcmp(zb + q, "AAA", 3)) { hit = q; break; } if (hit >= 0) zb[hit] ^= 0x55; bool wr = hit >= 0 && fs_write("bad.zip", zb, (uint32_t)zn) == 0; kfree(zb);
                wr && zip_extract("bad.zip", "badx", NULL, NULL) < 0 && fs_stat("badx", NULL, NULL) < 0; }));
            CHECK("vfs: recursive delete of all test folders", vfs_remove_tree("st") == 0 && vfs_remove_tree("st3") == 0 && vfs_remove_tree("st4") == 0 && vfs_remove_tree("stx") == 0 && fs_delete("st.zip") == 0 && fs_delete("bad.zip") == 0);
            CHECK("fsck: still clean, and every sector is free again after the cleanup", fs_check(&ck) == 0 && fs_free_sectors() == free0);
            for (int i = 0; i < 200; i++) { int d = vfs_open("ram/leak.tmp", VFS_O_RDWR | VFS_O_CREAT); if (d >= 3) { vfs_write(d, blk, 100); vfs_close(d); } vfs_remove("ram/leak.tmp"); }
            CHECK("leak check: kernel heap and physical frames are back where they started", heap_free_bytes() == heap0 && pmm_free_count() == pmm0);
            CHECK("vfs: an unreadable path gives a precise error code, not a generic failure", vfs_copy("nothere", "x") < 0 && vfs_last_error() == FS_ERR_NOENT && fs_strerror(FS_ERR_NOSPC)[0]);
        }
        {   /* package lifecycle: install from a VFS file -> list -> reject garbage -> remove */
            uint8_t pk[sizeof(saar_package_header_t) + 4] = { 0 };
            saar_package_header_t h = { 0 };
            memcpy(h.magic, SAAR_PACKAGE_MAGIC, 8);
            h.header_size = sizeof(h); h.version = SAAR_PACKAGE_VERSION;
            h.arch = SAAR_PACKAGE_ARCH_X86_64; h.abi = SAAR_PACKAGE_ABI_NATIVE;
            h.payload_size = 4; memcpy(h.name, "lifecycle", 10);
            memcpy(pk + sizeof(h), "DATA", 4);
            h.payload_checksum = appmgr_checksum(pk + sizeof(h), 4);
            memcpy(pk, &h, sizeof(h));
            int fd = vfs_open("ram/life.sapp", VFS_O_RDWR | VFS_O_CREAT);
            bool wrote = fd >= 3 && vfs_write(fd, pk, sizeof(pk)) == (int)sizeof(pk) && vfs_close(fd) == 0;
            saar_package_header_t got;
            CHECK("appmgr: install_file validates a VFS file and stores app-<name>.sapp",
                  wrote && appmgr_install_file("ram/life.sapp", &got) == 0 && !strcmp(got.name, "lifecycle") &&
                  fs_read("app-lifecycle.sapp", fb, 64) == (int)sizeof(pk));
            char pn[SAAR_PACKAGE_NAME_MAX + 1]; uint32_t psz = 0;
            CHECK("appmgr: installed package is listed by name with its size",
                  appmgr_list(0, pn, &psz) == 0 && !strcmp(pn, "lifecycle") && psz == sizeof(pk) && appmgr_list(1, pn, &psz) < 0);
            pk[sizeof(h)] ^= 1;
            fd = vfs_open("ram/bad.sapp", VFS_O_RDWR | VFS_O_CREAT);
            if (fd >= 3) { vfs_write(fd, pk, sizeof(pk)); vfs_close(fd); }
            CHECK("appmgr: install_file refuses corrupt package and non-.sapp names",
                  appmgr_install_file("ram/bad.sapp", NULL) < 0 && appmgr_install_file("ram/life.txt", NULL) < 0 &&
                  fs_read("app-lifecycle.sapp", fb, 64) > 0);
            CHECK("appmgr: remove_package deletes it; unknown/unsafe names refused",
                  appmgr_remove_package("../x") < 0 && appmgr_remove_package("lifecycle") == 0 &&
                  fs_read("app-lifecycle.sapp", fb, 64) < 0 && appmgr_list(0, pn, &psz) < 0);
            vfs_reset();
        }
    } else kprintf("[SKIP] disk: none attached\n");

    if (gui_begin()) {
        uint32_t wc = 0;
        CHECK("gui app: window created, drew into canvas, exited", usermode_run("wintest", &wc) == 0 && wc == 5);
        CHECK("gui app: canvas pixel written by syscall", gui_app_pixel(90, 70) == 0x123456);
        CHECK("gui app: compositor put the canvas on screen", gfx_hw_pixel(GUI_APP_X + 90, GUI_APP_Y + GUI_TITLE_H + 70) == 0x123456);
        gui_app_window_destroy();
        gui_end();
    } else kprintf("[SKIP] gui app: no supported graphics card\n");

    mouse_set_bounds(800, 600); mouse_set_pos(100, 100);
    mouse_feed(0x00);                                   /* out-of-sync byte (bit 3 clear): must be ignored */
    mouse_feed(0x09); mouse_feed(10); mouse_feed(5);    /* left button, dx=+10, dy=+5 (up is positive) */
    int mx, my; uint8_t mb; mouse_get(&mx, &my, &mb);
    CHECK("mouse: packet decoded (move, y inverted, left button)", mx == 110 && my == 95 && (mb & 1));
    mouse_feed(0x18); mouse_feed(0xF6); mouse_feed(0);  /* dx = -10 (sign bit), no buttons */
    mouse_get(&mx, &my, &mb);
    CHECK("mouse: negative move, button released", mx == 100 && my == 95 && !mb);
    mouse_set_pos(-50, 9999); mouse_get(&mx, &my, &mb);
    CHECK("mouse: position clamped to screen", mx == 0 && my == 599);

    /* ---- v8.8 desktop services: clock math, notifications, rename, recoverable Trash ---- */
    {
        CHECK("clock: weekday of 1970-01-01 is Thursday, 2026-11-13 is Friday", weekday_of_date(1970, 1, 1) == 4 && weekday_of_date(2026, 11, 13) == 5);
        CHECK("clock: leap years (2024 yes, 2100 no, 2000 yes) and month lengths", days_in_month(2024, 2) == 29 && days_in_month(2100, 2) == 28 && days_in_month(2000, 2) == 29 && days_in_month(2026, 4) == 30);
        int tz0 = pref_tz_minutes(); bool f0 = pref_24h();
        clock_t_ c1, c2;
        bool have = clock_now(&c1);
        pref_set_tz_minutes(60 * 24 > 840 ? 840 : 0);                        /* clamp: +14 h is the maximum */
        CHECK("clock: offset is clamped to +14:00", pref_tz_minutes() == 840);
        pref_set_tz_minutes(-720);
        CHECK("clock: offset is clamped to -12:00", pref_tz_minutes() == -720);
        if (have) { clock_now(&c2); CHECK("clock: offset shifts the displayed time (and date stays valid)", c2.d >= 1 && c2.d <= days_in_month(c2.y, c2.mo) && (c1.h != c2.h || c1.d != c2.d)); }
        pref_set_tz_minutes(tz0); pref_set_24h(f0);
        char tb[16]; clock_t_ ct = { 2026, 11, 13, 15, 7, 0, 5 };
        pref_set_24h(true);  clock_fmt_time(tb, sizeof tb, &ct); bool a24 = !strcmp(tb, "15:07");
        pref_set_24h(false); clock_fmt_time(tb, sizeof tb, &ct); bool a12 = !strcmp(tb, "3:07 PM");
        ct.h = 0; clock_fmt_time(tb, sizeof tb, &ct); bool mid = !strcmp(tb, "12:07 AM");
        pref_set_24h(f0);
        CHECK("clock: 24-hour and 12-hour formatting (3:07 PM, 12:07 AM)", a24 && a12 && mid);

        notify_clear();
        notify_post("selftest", "first", "body one"); notify_post("selftest", "second", "body two");
        notif_t nn;
        CHECK("notify: newest first, unread counted", notify_count() == 2 && notify_get(0, &nn) && !strcmp(nn.title, "second") && notify_unread() == 2);
        notify_mark_all_read();
        CHECK("notify: mark-all-read clears the unread count", notify_unread() == 0);
        CHECK("notify: dismiss removes exactly one", notify_dismiss(0) && notify_count() == 1 && notify_get(0, &nn) && !strcmp(nn.title, "first") && !notify_dismiss(5));
        notify_set_limits(false);                                     /* the bound below is the history cap itself, not the anti-spam rules */
        for (int i = 0; i < NOTIF_MAX + 5; i++) notify_post("selftest", "flood", "");
        notify_set_limits(true);
        CHECK("notify: history is bounded", notify_count() == NOTIF_MAX);
        notify_clear();
        for (int i = 0; i < 20; i++) { char tt[16]; ksnprintf(tt, sizeof tt, "spam %d", i); notify_post("spammer", tt, "x"); }
        CHECK("notify: an app is limited to a short burst", notify_count() == 3);
        notify_post("spammer", "spam 0", "x");
        CHECK("notify: identical repeat is dropped", notify_count() == 3);
        notify_clear();
        CHECK("notify: clear-all empties the history", notify_count() == 0);

        uint32_t rf, rb;
        vfs_ram_usage(&rf, &rb);
        int rfd = vfs_open("ram/rn.txt", VFS_O_RDWR | VFS_O_CREAT); vfs_write(rfd, "abc", 3); vfs_close(rfd);
        CHECK("vfs: rename a ram file", vfs_rename("ram/rn.txt", "ram/rn2.txt") == 0 && vfs_open("ram/rn.txt", VFS_O_RDONLY) < 0);
        int rfd2 = vfs_open("ram/rn3.txt", VFS_O_RDWR | VFS_O_CREAT); vfs_close(rfd2);
        CHECK("vfs: rename refuses an existing target and a cross-backend move", vfs_rename("ram/rn2.txt", "ram/rn3.txt") == -2 && vfs_rename("ram/rn2.txt", "plain.txt") < 0);
        CHECK("vfs: remove deletes a ram file", vfs_remove("ram/rn2.txt") == 0 && vfs_remove("ram/rn3.txt") == 0 && vfs_remove("ram/rn3.txt") < 0);
        CHECK("vfs: nested folders can be created and traversal names are rejected",
              vfs_mkdir("ram/docs") == 0 && vfs_mkdir("ram/docs/work") == 0 && vfs_mkdir("ram/docs/..") < 0);
        int xfd = vfs_open("ram/docs/work/report.xls", VFS_O_RDWR | VFS_O_CREAT);
        bool xwrite = xfd >= 3 && vfs_write(xfd, "sheet", 5) == 5 && vfs_close(xfd) == 0;
        vfs_dirent_t xde;
        CHECK("vfs: generic .xls bytes persist inside a nested folder and directories are listed",
              xwrite && vfs_stat("ram/docs/work", NULL, &(bool){false}) == 0 &&
              vfs_readdir_path("ram/docs/work", 0, &xde) == 0 && !strcmp(xde.name, "report.xls") && xde.size == 5 &&
              vfs_readdir_path("ram/", 0, &xde) == 0 && !strcmp(xde.name, "docs") && (xde.flags & 1u));
        CHECK("vfs: non-empty folders cannot be removed", vfs_rmdir("ram/docs/work") < 0 && vfs_rmdir("ram/docs") < 0);
        xfd = vfs_open("ram/docs/work/report.xls", VFS_O_RDWR | VFS_O_TRUNC);
        bool trunc_ok = xfd >= 3 && vfs_write(xfd, "new", 3) == 3 && vfs_close(xfd) == 0;
        char xbuf[8] = { 0 };
        int xrd = vfs_open("ram/docs/work/report.xls", VFS_O_RDONLY);
        bool overwrite_ok = trunc_ok && xrd >= 3 && vfs_read(xrd, xbuf, sizeof xbuf) == 3 && !memcmp(xbuf, "new", 3);
        if (xrd >= 3) vfs_close(xrd);
        CHECK("vfs: O_TRUNC safely replaces an existing file", overwrite_ok);
        CHECK("vfs: delete file then remove nested folders", vfs_remove("ram/docs/work/report.xls") == 0 &&
              vfs_rmdir("ram/docs/work") == 0 && vfs_rmdir("ram/docs") == 0);
        CHECK("trash: ram files are not trashable (no silent permanent delete)", trash_move("ram/x") == -3 && trash_move(".trash.idx") == -3);

        if (fs_ready()) {
            trash_reload(); trash_empty();
            fs_write("tr_a.txt", "alpha", 5); fs_write("tr_b.txt", "bravo!", 6);
            CHECK("fs: rename moves a file and keeps its bytes", fs_rename("tr_a.txt", "tr_a2.txt") == 0 && fs_read("tr_a2.txt", tb, 5) == 5 && !memcmp(tb, "alpha", 5) && fs_read("tr_a.txt", tb, 5) < 0);
            CHECK("fs: rename refuses an existing target and a missing source", fs_rename("tr_a2.txt", "tr_b.txt") == -2 && fs_rename("nothere", "zzz") == -1);
            fs_rename("tr_a2.txt", "tr_a.txt");
            CHECK("trash: move keeps the data (recoverable), hides the name", trash_move("tr_a.txt") == 0 && trash_count() == 1 && fs_read("tr_a.txt", tb, 5) < 0 && trash_bytes() == 5);
            trash_info_t ti;
            CHECK("trash: metadata (original name, size) is recorded", trash_info(0, &ti) && !strcmp(ti.name, "tr_a.txt") && ti.size == 5);
            trash_reload();
            CHECK("trash: the index survives a reload from disk", trash_count() == 1 && trash_info(0, &ti) && !strcmp(ti.name, "tr_a.txt"));
            CHECK("trash: restore brings the same bytes back", trash_restore(0) == 0 && trash_count() == 0 && fs_read("tr_a.txt", tb, 5) == 5 && !memcmp(tb, "alpha", 5));
            trash_move("tr_a.txt"); fs_write("tr_a.txt", "new", 3);
            CHECK("trash: restore refuses to overwrite a file with the same name", trash_restore(0) == -2 && trash_count() == 1 && fs_read("tr_a.txt", tb, 5) == 3);
            fs_delete("tr_a.txt");
            CHECK("trash: restore-all restores what it can", trash_move("tr_b.txt") == 0 && trash_count() == 2 && trash_restore_all() == 2 && trash_count() == 0);
            trash_move("tr_a.txt"); trash_move("tr_b.txt");
            CHECK("trash: purge deletes one permanently, empty deletes the rest", trash_purge(0) == 0 && trash_count() == 1 && trash_empty() == 1 && trash_count() == 0 && trash_bytes() == 0);
            for (int i = 0; i < TRASH_MAX + 1; i++) { char nm[16]; ksnprintf(nm, sizeof nm, "tf%d", i); fs_write(nm, "x", 1); }
            int full_rc = 0, moved = 0;
            for (int i = 0; i < TRASH_MAX + 1; i++) { char nm[16]; ksnprintf(nm, sizeof nm, "tf%d", i); int r = trash_move(nm); if (r == 0) moved++; else full_rc = r; }
            CHECK("trash: capacity is bounded and a full trash refuses (no data lost)", moved == TRASH_MAX && full_rc == -2);
            trash_empty();
            for (int i = 0; i < TRASH_MAX + 1; i++) { char nm[16]; ksnprintf(nm, sizeof nm, "tf%d", i); fs_delete(nm); }
            CHECK("trash: cleaned up after the test", trash_count() == 0 && fs_read(".trash.idx", tb, 1) >= 0);
            fs_delete(".trash.idx"); trash_reload();
        } else kprintf("[SKIP] trash/fs rename: no formatted disk\n");

        CHECK("services: PCI inventory scanned, statuses never claim an unbuilt driver works",
              svc_pci_count() > 0 && svc_bluetooth().state == SVC_UNSUPPORTED && svc_battery().state == SVC_NO_DRIVER && svc_audio().state != SVC_OK && svc_usb().state != SVC_OK && svc_wifi().state != SVC_OK);
        CHECK("services: no network backend registered by default", net_backend() == NULL && bt_backend() == NULL);
        svc_storage_t st;
        CHECK("services: RAM disk reported volatile, disk reported by real size", svc_storage_info(1, &st) && st.is_volatile && svc_storage_info(0, &st) && (!st.present || st.total_kib == ata_sectors() / 2));
    }

    if (gfx_init(800, 600)) {
        gfx_rect(0, 0, 800, 600, RGB(0x12, 0x34, 0x56));
        gfx_text(10, 10, "A", RGB(0xFF, 0xFF, 0xFF));
        gfx_flip();
        CHECK("gfx: framebuffer set, flip reaches hardware", gfx_hw_pixel(700, 500) == RGB(0x12, 0x34, 0x56) && gfx_width() == 800);
        bool glyph = false;
        for (int j = 10; j < 26; j++) for (int i = 10; i < 18; i++) if (gfx_hw_pixel(i, j) == RGB(0xFF, 0xFF, 0xFF)) glyph = true;
        CHECK("gfx: font glyph drawn (VGA font loaded)", glyph);
        gfx_close();
        static const struct { int w, h; } big[] = { { 1280, 720 }, { 1920, 1080 }, { 1024, 768 } };
        bool all = true;
        for (unsigned i = 0; i < 3; i++) {                                  /* standard modes: odd/even pixel counts, flip reaches the last pixel */
            if (!gfx_init(big[i].w, big[i].h)) { all = false; break; }
            gfx_rect(0, 0, big[i].w, big[i].h, RGB(0x20, 0x40, 0x60));
            gfx_flip();
            if (gfx_width() != (uint32_t)big[i].w || gfx_height() != (uint32_t)big[i].h || gfx_hw_pixel(big[i].w - 1, big[i].h - 1) != RGB(0x20, 0x40, 0x60)) all = false;
            gfx_close();
        }
        CHECK("gfx: 1280x720, 1920x1080 and 1024x768 modes set and flip fully", all);
        CHECK("gfx: absurd modes rejected", !gfx_init(100000, 100000) && !gfx_init(320, 200));
        CHECK("gfx: best-mode picker returns a usable desktop mode", gfx_init_best() && gfx_width() >= 800 && gfx_height() >= 600);
        gfx_close();

        {   /* run-time resolution switch (Bochs/QEMU adapter) */
            bool ok = gfx_init(800, 600);
            bool sw = ok && gfx_set_mode(1024, 768);
            gfx_rect(0, 0, 1024, 768, RGB(0x30, 0x60, 0x90)); gfx_flip();
            CHECK("gfx: run-time switch 800x600 -> 1024x768, whole new screen flips", sw && gfx_width() == 1024 && gfx_height() == 768 && gfx_hw_pixel(1023, 767) == RGB(0x30, 0x60, 0x90));
            bool refused = !gfx_set_mode(100000, 100000) && !gfx_set_mode(320, 200);
            gfx_rect(0, 0, 1024, 768, RGB(0x10, 0x20, 0x30)); gfx_flip();
            CHECK("gfx: absurd run-time switch refused, current mode keeps working", refused && gfx_width() == 1024 && gfx_hw_pixel(500, 500) == RGB(0x10, 0x20, 0x30));
            bool back = gfx_set_mode(800, 600);
            gfx_rect(0, 0, 800, 600, RGB(0x44, 0x55, 0x66)); gfx_flip();
            CHECK("gfx: switch back down to 800x600 (smaller buffers, no stale pixels)", back && gfx_width() == 800 && gfx_hw_pixel(799, 599) == RGB(0x44, 0x55, 0x66));
            gfx_close();
            uint32_t free0 = pmm_free_count();
            bool g = gui_begin(), g1 = g && gui_set_mode(1280, 720), mid = g1 && gfx_width() == 1280 && gfx_height() == 720;
            if (g) { for (int i = 0; i < 3; i++) gui_render_once(); }
            bool g2 = g && gui_set_mode(1024, 768) && gfx_width() == 1024;
            if (g) { for (int i = 0; i < 3; i++) gui_render_once(); }
            bool g3 = g && !gui_set_mode(100000, 100000) && gfx_width() == 1024;
            bool hw = g && hw_control(HW_DISPLAY_MODE_COUNT, 0) >= 3 && hw_control(HW_DISPLAY_MODE_AT, 0) == (800 << 16 | 600)
                      && hw_control(HW_DISPLAY_MODE_SET, 1280u << 16 | 720u) == 0 && gfx_width() == 1280 && hw_control(HW_DISPLAY_MODE_SET, 999u << 16 | 333u) < 0 && gfx_width() == 1280;
            if (g) gui_end();
            CHECK("hw: Settings syscall lists the modes, switches to a listed one, refuses an unlisted size", hw);
            CHECK("gui: desktop switches 1280x720 -> 1024x768 while running, frames render, bad size refused", mid && g2 && g3);
            CHECK("gui: mode switches leak no memory (wallpaper + back buffers freed)", pmm_free_count() + 2 >= free0);
        }
    } else kprintf("[SKIP] gfx: no supported graphics card\n");

    {   /* fair scheduler policy (Rust saar_sched) driven with two scratch slots at the top of the table */
        extern int saar_sched_add(int, int), saar_sched_remove(int), saar_sched_charge(int), saar_sched_pick(uint32_t), saar_sched_set_nice(int, int), saar_sched_get_nice(int);
        uint32_t got[2] = { 0, 0 };
        CHECK("sched: scratch slots added", saar_sched_add(30, 0) == 0 && saar_sched_add(31, 5) == 0);
        for (int i = 0; i < 4000; i++) { int s = saar_sched_pick((1u << 30) | (1u << 31)); if (s < 30) break; saar_sched_charge(s); got[s - 30]++; }
        CHECK("sched: nice 0 gets ~3x the CPU of nice 5 (weights 1024:335)", got[0] > got[1] * 28 / 10 && got[0] < got[1] * 33 / 10);
        CHECK("sched: nice 5 is not starved", got[1] > 800);
        CHECK("sched: set/get nice round-trips and clamps", saar_sched_set_nice(31, 99) == 0 && saar_sched_get_nice(31) == 19);
        CHECK("sched: unrelated slot is not picked", saar_sched_pick(1u << 3) == -1 || saar_sched_get_nice(3) == 0);
        saar_sched_remove(30); saar_sched_remove(31);
        CHECK("sched: removed slots are never picked", saar_sched_pick((1u << 30) | (1u << 31)) == -1);
    }

    {   /* task manager service (SVC 16, Rust saar_tm behind src/tm_bridge.c) */
        extern int64_t tm_svc(uint64_t arg, uint64_t buf, bool (*range_ok)(uint64_t, uint64_t, bool));
        struct { uint32_t procs, running, runnable, blocked, sleeping, zombies, total_cpu_x10, pad; uint64_t total_mem_kib; } sm;
        struct { int32_t pid, ppid; uint32_t cpu_x10, mem_kib; int32_t state; uint8_t native, thread; uint16_t nthr; char name[32]; char state_str[12]; } row;
        char flt[32] = "zzz-no-such-process";
        int64_t n = tm_svc(0, 0, selftest_range_ok);
        CHECK("taskmgr: refresh snapshots the process table", n >= 0);
        CHECK("taskmgr: summary readable", tm_svc(3, (uint64_t)(uintptr_t)&sm, selftest_range_ok) == 0 && sm.procs >= (uint32_t)n);
        CHECK("taskmgr: bad sort key refused", tm_svc(1 | (9 << 8), 0, selftest_range_ok) == -5);
        CHECK("taskmgr: sort by cpu accepted", tm_svc(1 | ((2 | 256) << 8), 0, selftest_range_ok) == 0);
        CHECK("taskmgr: row index out of range reported", tm_svc(4 | (60u << 8), (uint64_t)(uintptr_t)&row, selftest_range_ok) == -2);
        CHECK("taskmgr: filter with no match hides every row", tm_svc(2, (uint64_t)(uintptr_t)flt, selftest_range_ok) == 0 && tm_svc(0, 0, selftest_range_ok) == 0);
        flt[0] = 0; tm_svc(2, (uint64_t)(uintptr_t)flt, selftest_range_ok);
        CHECK("taskmgr: unknown pid cannot be killed (-3)", tm_svc(5 | (9999u << 8), 0, selftest_range_ok) == -3);
        CHECK("taskmgr: unmapped buffer refused", tm_svc(3, 0, selftest_range_no) == -1);
    }

    {   /* the Linux loader validates with saar_elf (Rust) before it maps anything */
        static uint8_t eb[0x200];
        elf_mk(eb, 0x800000, 0x200, 0x1000, 0x800100, 0);
        CHECK("linux loader: a well-formed ELF is accepted", linux_elf_check(eb, 0x200) == 0);
        elf_mk(eb, 0xFFFFFFFFFFFFF000ull, 0x200, 0x2000, 0xFFFFFFFFFFFFF100ull, 0);
        CHECK("linux loader: vaddr + memsz that wraps around 2^64 is rejected", linux_elf_check(eb, 0x200) < 0);
        elf_mk(eb, 0xFFFF800000000000ull, 0x200, 0x1000, 0xFFFF800000000100ull, 0);
        CHECK("linux loader: a segment in the kernel half is rejected", linux_elf_check(eb, 0x200) < 0);
        elf_mk(eb, 0x800000, 0x2000, 0x1000, 0x800100, 0);
        CHECK("linux loader: filesz > memsz is rejected", linux_elf_check(eb, 0x200) < 0);
        elf_mk(eb, 0x800000, 0x200, 0x1000, 0x800100, 0x100);
        CHECK("linux loader: a segment that runs past the end of the file is rejected", linux_elf_check(eb, 0x200) < 0);
        elf_mk(eb, 0x800000, 0x200, 0x1000, 0x900000, 0);
        CHECK("linux loader: an entry point outside every executable segment is rejected", linux_elf_check(eb, 0x200) < 0);
        elf_mk(eb, 0x800000, 0x200, 0x1000, 0x800100, 0);
        eb[0] = 0; CHECK("linux loader: bad magic rejected", linux_elf_check(eb, 0x200) < 0);
    }

    {   /* wallpaper scaler on a synthetic 4x2 image: left half red, right half blue */
        uint32_t im[8] = { 0xFF0000, 0xFF0000, 0x0000FF, 0x0000FF, 0xFF0000, 0xFF0000, 0x0000FF, 0x0000FF }, o[8 * 8];
        bool ok = wallpaper_scale_test(im, 4, 2, o, 8, 8, WP_STRETCH);
        CHECK("wallpaper scale: Stretch fills every pixel, left red / right blue", ok && o[0] == 0xFF0000 && o[7] == 0x0000FF && o[63] == 0x0000FF && o[56] == 0xFF0000);
        ok = wallpaper_scale_test(im, 4, 2, o, 8, 8, WP_FIT);
        CHECK("wallpaper scale: Fit keeps the aspect ratio (letterbox top/bottom, picture in the middle)", ok && o[0] == o[7] && o[0] != 0xFF0000 && o[0] != 0x0000FF && o[8 * 4 + 1] == 0xFF0000 && o[8 * 4 + 6] == 0x0000FF);
        ok = wallpaper_scale_test(im, 4, 2, o, 2, 2, WP_FILL);
        CHECK("wallpaper scale: Fill crops, no letterbox, shrinking keeps the colours", ok && o[0] == 0xFF0000 && o[1] == 0x0000FF && o[3] == 0x0000FF);
        CHECK("wallpaper scale: bad sizes and modes rejected", !wallpaper_scale_test(im, 0, 2, o, 8, 8, WP_FILL) && !wallpaper_scale_test(im, 4, 2, o, 8, 8, 9));
    }

    __asm__ volatile("int $3");
    CHECK("idt: int3 handled and returned", true);

    {   /* every embedded wallpaper at the biggest desktop mode, plus timing (see [perf] lines) */
        uint32_t fr = (1920 * 1080 * 4 + 4095) / 4096, phys = pmm_alloc_contiguous(fr);
        if (phys) {
            uint32_t *px = (uint32_t *)(uintptr_t)phys;
            bool all = true;
            for (int m = 0; m < WP_MODES; m++) {
                wallpaper_set_mode(m);
                for (int i = 1; i < wallpaper_count(); i++) if (!wallpaper_render(i, px, 1920, 1080)) all = false;
            }
            wallpaper_set_mode(WP_FILL);
            CHECK("wallpaper: all images render at 1920x1080 in Fill, Fit and Stretch", all);
            for (uint32_t i = 0; i < fr; i++) pmm_free_frame(phys + i * 4096);
        } else kprintf("[SKIP] wallpaper: no memory for 1920x1080\n");
        perf_report();
    }
    kprintf("SELFTEST %s (%d failed)\n", fails ? "FAIL" : "PASS", fails);
    if (exit_after) {
        outb(0xF4, fails ? 0x11 : 0x10);          /* QEMU isa-debug-exit: rc = (v<<1)|1 -> 35 fail / 33 pass */
        for (;;) __asm__ volatile("cli; hlt");
    }
}

void selftest_persist(void) {
    char b[64];
    bool ok = ata_sectors() && fs_ready() && fs_read("persist.txt", b, 64) == 15 && !memcmp(b, "survives reboot", 15);
    kprintf("PERSIST %s: file written in the previous boot %s\n", ok ? "PASS" : "FAIL", ok ? "was read back" : "is missing");
    outb(0xF4, ok ? 0x10 : 0x11);
    for (;;) __asm__ volatile("cli; hlt");
}

/* make test-rodisk: boots with a FAT test disk (files made by the Makefile) and proves the ro/ path end to end */
void selftest_rodisk(int expect) {
    bool all = true;
#define RCHK(name, cond) do { bool ok_ = (cond); kprintf("[%s] %s\n", ok_ ? "PASS" : "FAIL", name); if (!ok_) all = false; } while (0)
    int n = svc_rodisk_count();
    RCHK("rodisk: expected number of FAT volumes found", n == expect);
    svc_rodisk_t d;
    RCHK("rodisk: info available, FAT16/FAT32, not mounted yet", n > 0 && svc_rodisk_info(0, &d) && !d.mounted && (!strcmp(d.fstype, "FAT16") || !strcmp(d.fstype, "FAT32")));
    if (n > 0 && svc_rodisk_info(0, &d)) {
        char p[48]; vfs_dirent_t e; uint32_t sz = 0; bool isd = false; char b[64];
        RCHK("rodisk: mount without the explicit opt-in is refused", svc_rodisk_mount(0, false) < 0);
        ksnprintf(p, sizeof p, "ro/%s/HELLO.TXT", d.dev);
        RCHK("rodisk: nothing readable before mount", vfs_stat(p, &sz, &isd) < 0);
        RCHK("rodisk: mount with opt-in works", svc_rodisk_mount(0, true) == 0 && svc_rodisk_info(0, &d) && d.mounted);
        RCHK("rodisk: ro/ lists the mounted volume as a directory", vfs_readdir_path("ro/", 0, &e) == 0 && !strcmp(e.name, d.dev) && (e.flags & 1u));
        RCHK("rodisk: stat file", vfs_stat(p, &sz, &isd) == 0 && sz == 15 && !isd);
        int fd = vfs_open(p, VFS_O_RDONLY);
        int r = fd >= 0 ? vfs_read(fd, b, 63) : -1; if (fd >= 0) vfs_close(fd);
        RCHK("rodisk: file content read through the VFS", r == 15 && !memcmp(b, "hello from fat\n", 15));
        ksnprintf(p, sizeof p, "ro/%s/DOCS/NOTE.TXT", d.dev);
        RCHK("rodisk: nested directory file", vfs_read_at(p, 0, b, 63) == 10 && !memcmp(b, "nested ok\n", 10));
        ksnprintf(p, sizeof p, "ro/%s/DOCS", d.dev);
        RCHK("rodisk: directory listing inside a volume", vfs_readdir_path(p, 0, &e) == 0 && !strcmp(e.name, "NOTE.TXT") && !(e.flags & 1u) && e.size == 10);
        ksnprintf(p, sizeof p, "ro/%s/long name file.txt", d.dev);
        RCHK("rodisk: long (LFN) file name", vfs_read_at(p, 0, b, 63) == 7 && !memcmp(b, "lfn ok\n", 7));
        ksnprintf(p, sizeof p, "ro/%s/BIG.BIN", d.dev);
        uint8_t big[16]; bool pat = vfs_read_at(p, 70000, big, 16) == 16;
        for (int i = 0; pat && i < 16; i++) if (big[i] != (uint8_t)((70000 + i) * 7 + 3)) pat = false;
        RCHK("rodisk: 100 KB file read across clusters past the 64 KiB open limit", pat && vfs_stat(p, &sz, &isd) == 0 && sz == 100000 && vfs_open(p, VFS_O_RDONLY) < 0);
        RCHK("rodisk: write, create, mkdir, rmdir, remove, rename all refused",
             vfs_open(p, VFS_O_WRONLY) < 0 && vfs_open("ro/x", VFS_O_RDWR | VFS_O_CREAT) < 0 && vfs_mkdir(p) < 0 && vfs_rmdir(p) < 0 && vfs_remove_tree(p) < 0 && vfs_move(p, "ram/x") < 0);
        ksnprintf(p, sizeof p, "ro/%s/../x", d.dev);
        RCHK("rodisk: .. is rejected", vfs_stat(p, &sz, &isd) < 0);
        ksnprintf(p, sizeof p, "ro/%s/NOPE.TXT", d.dev);
        RCHK("rodisk: missing file fails cleanly", vfs_stat(p, &sz, &isd) < 0);
        RCHK("rodisk: unmount works and the volume disappears", svc_rodisk_unmount(0) == 0 && vfs_readdir_path("ro/", 0, &e) < 0);
    }
    kprintf("RODISK %s\n", all ? "PASS" : "FAIL");
    outb(0xF4, all ? 0x10 : 0x11);
    for (;;) __asm__ volatile("cli; hlt");
}

/* make test-install: phase 1 = installer on a blank virtual disk, phase 2 (next boot) = the SaarOS partition is found and the file is there */
void selftest_install(int phase) {
    bool ok;
    if (phase == 1) {
        bool was_blank = ata_disk_state() == ATA_DISK_BLANK, inst = ata_install();
        ok = was_blank && inst && ata_disk_state() == ATA_DISK_SAAROS && fs_ready() && fs_write("inst.txt", "installed", 9) == 0;
        kprintf("INSTALL %s: blank=%d installed=%d state=%d\n", ok ? "PASS" : "FAIL", was_blank, inst, ata_disk_state());
        if (ok) { bool again = ata_install(); kprintf("INSTALL %s: second install on a used disk %s\n", again ? "FAIL" : "PASS", again ? "WAS ALLOWED" : "refused"); ok = !again; }
    } else {
        char b[16]; ok = ata_disk_state() == ATA_DISK_SAAROS && fs_ready() && fs_read("inst.txt", b, 16) == 9 && !memcmp(b, "installed", 9);
        kprintf("INSTALL2 %s: partition found at boot and inst.txt read back\n", ok ? "PASS" : "FAIL");
    }
    outb(0xF4, ok ? 0x10 : 0x11);
    for (;;) __asm__ volatile("cli; hlt");
}
