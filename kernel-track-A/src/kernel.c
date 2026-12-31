#include "kernel.h"
#include "net.h"
#include "port.h"
#include "system.h"

void kpanic(const char *msg) {
    vga_set_color(0x4F);
    kprintf("\n*** KERNEL PANIC: %s ***\n", msg);
    for (;;) __asm__ volatile("cli; hlt");
}

void system_reset(void) {
    for (int i = 0; i < 100000 && inb(0x64) != 0xFF && (inb(0x64) & 2); i++) ;      /* bounded: a PC without i8042 reads 0xFF forever */
    outb(0x64, 0xFE);                 /* keyboard controller: pulse CPU reset line */
    outb(0xCF9, 0x02); outb(0xCF9, 0x06);   /* chipset reset control register (PCs without i8042) */
    { struct { uint16_t l; uint64_t b; } __attribute__((packed)) nil = { 0, 0 }; __asm__ volatile("lidt %0; int3" :: "m"(nil)); }   /* last resort: triple fault */
    for (;;) __asm__ volatile("cli; hlt");
}

/* Deliberate faults for the boot crash tests (cmdline crashtest=NAME). Each must end in a readable exception report + halt,
 * never a silent triple-fault reboot. */
static volatile uint64_t crash_sink;
static uint64_t crash_recurse(uint64_t n) __attribute__((noinline));
static uint64_t crash_recurse(uint64_t n) { if (n == ~0ULL) return 0; volatile uint8_t pad[256]; pad[0] = (uint8_t)n; crash_sink += pad[0]; return crash_recurse(n + 1) + pad[0]; }
static void crashtest(const char *name) {
    kprintf("[crashtest] %s\n", name);
    if (!strcmp(name, "pf")) { *(volatile int *)0x200000000ULL = 1; }
    else if (!strcmp(name, "gp")) { *(volatile int *)0x8000000000000000ULL = 1; }
    else if (!strcmp(name, "ud")) { __asm__ volatile("ud2"); }
    else if (!strcmp(name, "div")) { volatile int z = 0; crash_sink = (uint64_t)(100 / z); }
    else if (!strcmp(name, "df")) { __asm__ volatile("mov %0, %%rsp; ud2" :: "r"(0x200000000ULL)); }   /* exception with an unusable stack -> #DF on its own IST stack */
    else if (!strcmp(name, "so")) { crash_sink = crash_recurse(0); }
    kprintf("[crashtest] unknown or returned\n");
}

void kmain(uint32_t magic, multiboot_info_t *mbi) {
    serial_init();
    vga_init();
    vga_set_color(0x0B);
    kprintf("%s v%s (%s)\n", OS_NAME, OS_VERSION, OS_ARCH);
    vga_set_color(0x07);
    if (magic != MULTIBOOT_MAGIC) kpanic("not booted by a multiboot loader");

    gdt_init();      kprintf("[boot] GDT ok\n");
    linux_init();    kprintf("[boot] linux compat: SYSCALL entry + SSE enabled\n");
    idt_init();      kprintf("[boot] IDT + PIC ok\n");
    pmm_init(mbi);   kprintf("[boot] PMM ok: %u KiB usable\n", pmm_total_count() * 4);
    heap_init();     kprintf("[boot] heap ok: %u KiB\n", heap_size() / 1024);
    paging_init();   kprintf("[boot] long mode ok (4-level paging, 4 GiB identity map)\n");
    paging_guard_stack(); kprintf("[boot] kernel stack guard page installed\n");
    vmm_init();      kprintf("[boot] vmm ok (4 KiB pages, demand paging at 0x8000000000)\n");
    timer_init(100); perf_init(); kprintf("[boot] PIT @ 100 Hz\n");
    keyboard_init(); kprintf("[boot] keyboard ok\n");
    mouse_init();    kprintf("[boot] mouse ok\n");
    usb_init();
    if (ata_init()) {
        { bool m = fs_mount(); kprintf("[boot] disk: %u KiB, filesystem %s\n", ata_sectors() / 2, fs_state() == FS_STATE_DAMAGED ? "SaarFS DAMAGED: read-only, run fsck, do not format" : m ? "SaarFS ok" : fs_state() == FS_STATE_UNSUPPORTED ? "unknown layout, not mounted" : "none ('format yes' to create)"); }
    } else kprintf("[boot] no disk\n");
    if ((mbi->flags & (1u << 12)) && mbi->fb_type == 1) {
                uint32_t bpp = mbi->fb_bpp, pitch = mbi->fb_pitch;
        if (gfx_set_boot_fb(mbi->fb_addr, pitch, mbi->fb_width, mbi->fb_height, bpp)) kprintf("[boot] bootloader framebuffer %ux%u pitch %u @ 0x%x (UEFI GOP/VBE)\n", mbi->fb_width, mbi->fb_height, mbi->fb_pitch, (uint32_t)mbi->fb_addr);
        else kprintf("[boot] bootloader framebuffer unusable (%ux%u %ubpp pitch %u @ 0x%x): need 32bpp below 4 GiB, >=640x480\n", mbi->fb_width, mbi->fb_height, mbi->fb_bpp, mbi->fb_pitch, (uint32_t)mbi->fb_addr);
    }
    svc_init();      kprintf("[boot] pci: %d device(s)\n", svc_pci_count());
    prefs_load();
    __asm__ volatile("sti");
    if (mbi->flags & (1u << 2)) {                                 /* cmdline res=WxH picks the desktop resolution */
        const char *r = strstr((const char *)(uintptr_t)mbi->cmdline, "res=");
        uint32_t rw = 0, rh = 0;
        if (r) {
            for (r += 4; *r >= '0' && *r <= '9'; r++) rw = rw * 10 + (uint32_t)(*r - '0');
            if (*r == 'x') for (r++; *r >= '0' && *r <= '9'; r++) rh = rh * 10 + (uint32_t)(*r - '0');
            gfx_pref_mode(rw, rh);
        }
    }
    if ((mbi->flags & (1u << 2)) && strstr((const char *)(uintptr_t)mbi->cmdline, "uitest-net")) svc_enable_test_backends();

    if (mbi->flags & (1u << 2)) {
        const char *ct = strstr((const char *)(uintptr_t)mbi->cmdline, "crashtest=");
        if (ct) { char nm[8] = { 0 }; ct += 10; for (int i = 0; i < 7 && *ct && *ct != ' '; i++) nm[i] = *ct++; crashtest(nm); }
    }
    if ((mbi->flags & (1u << 2)) && strstr((const char *)(uintptr_t)mbi->cmdline, "nettcp")) {
        bool ok = net_selftest_tcp(7777);
        outb(0xF4, ok ? 0x10 : 0x11);
        for (;;) __asm__ volatile("cli; hlt");
    }
    if ((mbi->flags & (1u << 2)) && strstr((const char *)(uintptr_t)mbi->cmdline, "nettest")) {
        bool ok = e1000_selftest() && net_selftest();
        outb(0xF4, ok ? 0x10 : 0x11);
        for (;;) __asm__ volatile("cli; hlt");
    }
    if ((mbi->flags & (1u << 2)) && strstr((const char *)(uintptr_t)mbi->cmdline, "gbench")) {
        gui_bench(60);
        outb(0xF4, 0x10);
        for (;;) __asm__ volatile("cli; hlt");
    }
    if ((mbi->flags & (1u << 2)) && strstr((const char *)(uintptr_t)mbi->cmdline, "selftest")) {
        if (strstr((const char *)(uintptr_t)mbi->cmdline, "selftest-install2")) selftest_install(2);
        if (strstr((const char *)(uintptr_t)mbi->cmdline, "selftest-install")) selftest_install(1);
        if (strstr((const char *)(uintptr_t)mbi->cmdline, "selftest-persist")) selftest_persist();
        const char *rp = strstr((const char *)(uintptr_t)mbi->cmdline, "selftest-rodisk=");
        if (rp) selftest_rodisk(rp[16] - '0');
        selftest_run(true);
    }
    if ((mbi->flags & (1u << 2)) && strstr((const char *)(uintptr_t)mbi->cmdline, "autogui") && fs_state() == FS_STATE_UNFORMATTED && fs_format()) { fs_mount(); kprintf("[boot] blank disk formatted (autogui)\n"); }  /* blank disk only; existing SaarFS or unknown layout is never touched */
    if ((mbi->flags & (1u << 2)) && strstr((const char *)(uintptr_t)mbi->cmdline, "autogui")) { kprintf("[boot] desktop starting (autogui)\n"); gui_demo(); }  /* VM/laptop: start desktop directly (gui_demo falls back to shell_run if no supported display) */
    shell_run();
}
