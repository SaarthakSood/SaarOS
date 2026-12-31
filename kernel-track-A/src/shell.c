#include "kernel.h"
#include "net.h"
#include "acpi.h"
#include "audio.h"
#include "vdrv.h"
#include "system.h"
#include "port.h"
#include "appmgr.h"

static void readline(char *buf, int max) {
    int n = 0;
    for (;;) {
        char c = keyboard_getchar();
        if (c == '\n') { kputc('\n'); buf[n] = 0; return; }
        if (c == '\b') { if (n > 0) { n--; kputc('\b'); } continue; }
        if (c >= 32 && c < 127 && n < max - 1) { buf[n++] = c; kputc(c); }
    }
}
static uint32_t atou(const char *s) { uint32_t n = 0; while (*s >= '0' && *s <= '9') n = n * 10 + (uint32_t)(*s++ - '0'); return n; }

static void cmd_help(const char *a);
static void cmd_clear(const char *a) { (void)a; vga_clear(); }
static void cmd_version(const char *a) { (void)a; kprintf("%s v%s (x86_64, multiboot)\n", OS_NAME, OS_VERSION); }
static void cmd_echo(const char *a) { kprintf("%s\n", a); }
static void cmd_mem(const char *a) {
    (void)a;
    kprintf("RAM usable: %u KiB | free: %u KiB | used: %u KiB\n",
            pmm_total_count() * 4, pmm_free_count() * 4, (pmm_total_count() - pmm_free_count()) * 4);
    kprintf("kernel image: %p - %p (%u KiB)\n", (void *)kernel_start, (void *)kernel_end,
            (unsigned)((uintptr_t)(kernel_end - kernel_start) / 1024));
}
static void cmd_heap(const char *a) {
    (void)a;
    kprintf("heap: %u KiB total, %u KiB free\n", heap_size() / 1024, heap_free_bytes() / 1024);
}
static void cmd_uptime(const char *a) {
    (void)a;
    uint32_t s = timer_ticks() / timer_hz();
    kprintf("up %u min %u s (%u ticks)\n", s / 60, s % 60, timer_ticks());
}
static void cmd_sleep(const char *a) { timer_sleep_ms(atou(a)); }
static void cmd_selftest(const char *a) { (void)a; selftest_run(false); }
static void cmd_bp(const char *a) { (void)a; __asm__ volatile("int $3"); }
static void cmd_crash(const char *a) { (void)a; __asm__ volatile("mov $1, %%eax; xor %%ecx, %%ecx; div %%ecx" : : : "eax", "ecx", "edx"); }
static void cmd_progs(const char *a) {
    (void)a;
    for (int i = 0; usermode_prog_name(i); i++) kprintf("  %s\n", usermode_prog_name(i));
}
static void cmd_run(const char *a) {
    if (!*a) { kprintf("usage: run <program>   (see 'progs')\n"); return; }
    uint32_t code;
    if (usermode_run(a, &code) < 0) { kprintf("run: no such program: %s\n", a); return; }
    if ((code >> 16) == 0xDEAD) kprintf("[kernel] '%s' was killed by exception %u\n", a, code & 0xFFFF);
    else kprintf("[kernel] '%s' exited with code %u\n", a, code);
}
static void cmd_linux(const char *a) {
    if (!*a) { kprintf("usage: linux <program|file>   static x86-64 Linux ELF. embedded:"); for (int i = 0; linux_prog_name(i); i++) kprintf(" %s", linux_prog_name(i)); kprintf("\n"); return; }
    uint32_t code = 0;
    int r = linux_run_prog(a, &code);
    if (r == -1) r = linux_run_file(a, &code);
    if (r < 0) { kprintf("linux: %s: %s\n", a, linux_strerr(r)); return; }
    if ((code >> 16) == 0xDEAD) kprintf("[kernel] '%s' was killed by exception %u\n", a, code & 0xFFFF);
    else kprintf("[kernel] '%s' exited with code %u\n", a, code);
}
static void cmd_lxsys(const char *a) { (void)a; linux_missing_report(); }
static void cmd_disk(const char *a) {
    (void)a;
    if (!ata_sectors()) { kprintf("no disk (start QEMU with -drive file=disk.img,format=raw,if=ide)\n"); return; }
    fs_info_t in; fs_info(&in);
    const char *st = in.state == FS_STATE_OK ? "SaarFS" : in.state == FS_STATE_DAMAGED ? "SaarFS DAMAGED (read-only, run 'fsck', do NOT format)" :
                     in.state == FS_STATE_UNSUPPORTED ? "unknown SaarFS layout (not mounted)" : "none (use 'format yes')";
    kprintf("disk: %u KiB | filesystem: %s | free: %u KiB (largest piece %u KiB) | items %u/%u\n", ata_sectors() / 2, st,
            in.free_sectors / 2, in.largest_free / 2, in.used_entries, in.max_entries);
}
static void cmd_fsck(const char *a) {
    (void)a; fs_check_t c;
    if (fs_state() != FS_STATE_OK && fs_state() != FS_STATE_DAMAGED) { kprintf("fsck: no mounted SaarFS\n"); return; }
    int rc = fs_check(&c);
    kprintf("fsck: %u entries (%u files, %u folders): bad names %u, duplicates %u, orphans %u, bad extents %u, overlaps %u -> %s\n",
            c.entries, c.files, c.dirs, c.bad_name, c.duplicates, c.orphans, c.bad_extent, c.overlaps, rc ? "ERRORS (volume is read-only; nothing was changed)" : "clean");
}
static void cmd_format(const char *a) {
    int st = fs_state();
    if ((st == FS_STATE_OK || st == FS_STATE_DAMAGED) && strcmp(a, "force")) {      /* never wipe a volume that holds a SaarFS by accident */
        fs_info_t in; fs_info(&in);
        kprintf("this disk already holds SaarFS (%u items). To ERASE it type: format force\n", in.used_entries); return;
    }
    if (strcmp(a, "yes") && strcmp(a, "force")) { kprintf("this ERASES the disk's files. Type: format yes\n"); return; }
    kprintf(fs_format() ? "formatted.\n" : "format failed (no disk?)\n");
}

static void cmd_disks(const char *a) {
    (void)a; static const char *const nm[] = { "no disk", "blank", "raw SaarFS (legacy layout)", "SaarOS partition (MBR type 0x53)", "holds other data (never touched)" };
    int st = ata_disk_state(); kprintf("disk: %u sectors, %s; writes %s\n", ata_sectors(), nm[st], ata_writes_allowed() ? "allowed (virtual test disk)" : "LOCKED");
}
static void cmd_install(const char *a) {
    if (strcmp(a, "yes")) { kprintf("install: creates an MBR + SaarOS partition + SaarFS on a BLANK virtual disk only. Type: install yes\n"); return; }
    if (!ata_writes_allowed()) { kprintf("install refused: disk writes are locked (release build or real hardware)\n"); return; }
    if (ata_disk_state() != ATA_DISK_BLANK) { kprintf("install refused: the disk is not blank (nothing was written)\n"); return; }
    kprintf(ata_install() ? "installed: SaarOS partition created, SaarFS formatted inside it\n" : "install failed\n");
}
static void cmd_ls(const char *a) {
    (void)a;
    char n[32]; uint32_t sz;
    if (!fs_ready()) { kprintf("no filesystem\n"); return; }
    int count = 0;
    for (int i = 0; fs_list(i, n, &sz) == 0; i++) { kprintf("  %s%s%u bytes\n", n, "    ", sz); count++; }
    if (!count) kprintf("  (empty)\n");
}
static void cmd_rodisk(const char *a) {      /* rodisk | rodisk mount N | rodisk umount N | then: ls via "lsro <path>" */
    int n = svc_rodisk_count();
    if (!strncmp(a, "mount ", 6) || !strncmp(a, "umount ", 7)) {
        bool m = a[0] == 'm'; int i = a[m ? 6 : 7] - '0';
        int r = m ? svc_rodisk_mount(i, true) : svc_rodisk_unmount(i);     /* typing the command is the explicit opt-in */
        kprintf(r == 0 ? "ok\n" : "failed\n"); return;
    }
    if (!n) { kprintf("no FAT16/FAT32 volumes found on the SATA/NVMe disk\n"); return; }
    for (int i = 0; i < n; i++) { svc_rodisk_t d; if (svc_rodisk_info(i, &d)) kprintf("  %d  ro/%s  %s  %u MiB  %s\n", i, d.dev, d.fstype, d.size_mib, d.mounted ? "mounted (read-only)" : "not mounted"); }
    kprintf("usage: rodisk mount N | rodisk umount N | lsro <path> | catro <path>\n");
}
static void cmd_lsro(const char *a) {
    vfs_dirent_t e; int c = 0;
    for (int i = 0; vfs_readdir_path(a[0] ? a : "ro/", i, &e) == 0; i++, c++) kprintf("  %s%s  %u\n", e.name, (e.flags & 1u) ? "/" : "", e.size);
    if (!c) kprintf("  (empty or not mounted)\n");
}
static void cmd_catro(const char *a) {
    static char buf[2049]; int r = vfs_read_at(a, 0, buf, 2048);
    if (r < 0) { kprintf("catro: cannot read '%s'\n", a); return; }
    buf[r] = 0; kprintf("%s\n", buf);
}
static void cmd_cat(const char *a) {
    static char buf[4097];
    int r = fs_read(a, buf, 4096);
    if (r < 0) { kprintf("cat: cannot read '%s'\n", a); return; }
    buf[r] = 0;
    kprintf("%s\n", buf);
}
static void cmd_write(const char *a) {
    char name[32]; int i = 0;
    while (a[i] && a[i] != ' ' && i < 31) { name[i] = a[i]; i++; }
    name[i] = 0;
    while (a[i] == ' ') i++;
    if (!name[0]) { kprintf("usage: write <file> <text>\n"); return; }
    kprintf(fs_write(name, a + i, (uint32_t)strlen(a + i)) == 0 ? "saved %s\n" : "write failed (%s)\n", name);
}
static void cmd_mkdir(const char *a) { kprintf(fs_mkdir(a) == 0 ? "folder created\n" : "mkdir failed\n"); }
static void cmd_rm(const char *a) { kprintf(fs_delete(a) == 0 ? "deleted\n" : "rm: no such file\n"); }
static void cmd_appcheck(const char *a) {
    app_compat_result_t r = appmgr_classify_filename(a);
    kprintf("format: %s\nstatus: ", r.format_name);
    if (r.status == APP_CHECK_READY) kputs("ready\n");
    else if (r.status == APP_CHECK_VALIDATED_NOT_RUNNABLE) kputs("validated format, runtime incomplete\n");
    else if (r.status == APP_CHECK_RUNTIME_MISSING) kputs("runtime missing\n");
    else if (r.status == APP_CHECK_NETWORK_STACK_MISSING) kputs("network/browser stack missing\n");
    else kputs("unsupported\n");
    kprintf("details: %s\n", r.reason);
}
static void cmd_pkgcheck(const char *a) {
    uint32_t size = 0;
    if (!*a || vfs_finddir(a, &size) < 0 || size > SAAR_PACKAGE_MAX_BYTES) {
        kputs("usage: pkgcheck <stored .sapp file> (file must be <= 64 KiB)\n"); return;
    }
    uint8_t *buf = kmalloc(size ? size : 1);
    if (!buf) { kputs("pkgcheck: out of memory\n"); return; }
    int fd = vfs_open(a, VFS_O_RDONLY);
    int n = fd >= 3 ? vfs_read(fd, buf, size) : -1;
    if (fd >= 3) vfs_close(fd);
    saar_package_header_t h;
    if (n >= 0 && (uint32_t)n == size && appmgr_validate_package(buf, size, &h) == 0)
        kprintf("valid SaarOS package: %s | x86_64 native ABI v%u | %u-byte payload\n", h.name, h.version, h.payload_size);
    else kputs("invalid package or unsupported package version\n");
    kfree(buf);
    kputs("Note: validation is not execution; native ELF loader/process isolation are still pending.\n");
}
static void cmd_pkginstall(const char *a) {
    saar_package_header_t h;
    if (!*a) { kputs("usage: pkginstall <file.sapp> (VFS path, e.g. ram/x.sapp or a SaarFS file)\n"); return; }
    if (!fs_ready()) { kputs("pkginstall: no mounted SaarFS volume (try 'disk')\n"); return; }
    if (appmgr_install_file(a, &h) == 0) kprintf("installed package %s (%u-byte payload). Not runnable yet: no ELF loader/process model.\n", h.name, h.payload_size);
    else kputs("pkginstall: file missing, not a valid .sapp, or disk full\n");
}
static void cmd_pkglist(const char *a) {
    (void)a;
    char nm[SAAR_PACKAGE_NAME_MAX + 1]; uint32_t sz; int n = 0;
    for (int i = 0; appmgr_list(i, nm, &sz) == 0; i++) { kprintf("  %s  (%u bytes)\n", nm, sz); n++; }
    if (!n) kputs("no packages installed\n");
}
static void cmd_pkgrm(const char *a) {
    kputs(*a && appmgr_remove_package(a) == 0 ? "package removed\n" : "pkgrm: no such package (use the package name, see 'pkglist')\n");
}
static void cmd_gui(const char *a) { (void)a; gui_demo(); }

static void cmd_dhcp(const char *a) {
    (void)a;
    if (!net_init()) { kprintf("net: no e1000 device\n"); return; }
    if (!net_dhcp_discover(20000000u)) { kprintf("net: dhcp failed\n"); return; }
    const net_cfg_t *c = net_config();
    kprintf("ip=%u.%u.%u.%u mask=%u.%u.%u.%u gw=%u.%u.%u.%u dns=%u.%u.%u.%u\n",
            (c->ip >> 24) & 0xFF, (c->ip >> 16) & 0xFF, (c->ip >> 8) & 0xFF, c->ip & 0xFF,
            (c->mask >> 24) & 0xFF, (c->mask >> 16) & 0xFF, (c->mask >> 8) & 0xFF, c->mask & 0xFF,
            (c->gateway >> 24) & 0xFF, (c->gateway >> 16) & 0xFF, (c->gateway >> 8) & 0xFF, c->gateway & 0xFF,
            (c->dns >> 24) & 0xFF, (c->dns >> 16) & 0xFF, (c->dns >> 8) & 0xFF, c->dns & 0xFF);
}

static void cmd_acpi(const char *a) {
    (void)a;
    if (!acpi_get_info()->valid && !acpi_init()) { kprintf("acpi: no valid tables\n"); return; }
    const acpi_info_t *i = acpi_get_info();
    kprintf("acpi rev=%u fadt=%d (pm1a=0x%x) madt=%d (cpus=%u ioapics=%u lapic=0x%x) batt=%d\n",
            i->revision, i->has_fadt, i->pm1a_cnt, i->has_madt, i->cpu_count, i->ioapic_count,
            i->lapic_addr, acpi_battery_percent());
}

static void cmd_beep(const char *a) {
    (void)a;
    if (!audio_beep(440, 120)) kprintf("audio: no AC97 device\n");
}

static void cmd_vdrv(const char *a) {
    while (*a == ' ') a++;
    if (!strcmp(a, "on")) { vdrv_enable_all(true); kprintf("vdrv: virtual wifi/bt/printer/usb enabled\n"); return; }
    if (!strcmp(a, "off")) { vdrv_enable_all(false); kprintf("vdrv: virtual backends disabled\n"); return; }
    if (!strncmp(a, "print ", 6)) {
        int id = vdrv_print_submit(0, "shell-job", a + 6, (uint32_t)strlen(a + 6));
        kprintf(id > 0 ? "vdrv: printed job #%d on virtual printer 0\n" : "vdrv: print failed (enable with 'vdrv on')\n", id);
        return;
    }
    kprintf("vdrv: %s  printers=%d  usb=%d  jobs=%d\n",
            vdrv_is_enabled() ? "ON" : "OFF", vdrv_printer_count(), vdrv_usb_count(), vdrv_job_count());
    kprintf("usage: vdrv on | vdrv off | vdrv status | vdrv print <text>\n");
}
static void cmd_halt(const char *a) { (void)a; kprintf("System halted.\n"); for (;;) __asm__ volatile("cli; hlt"); }
static void cmd_reboot(const char *a) { (void)a; system_reset(); }

typedef struct { const char *name, *help; void (*fn)(const char *); } cmd_t;
static const cmd_t cmds[] = {
    {"help",     "list commands",                cmd_help},
    {"clear",    "clear screen",                 cmd_clear},
    {"version",  "OS version",                   cmd_version},
    {"echo",     "echo <text>",                  cmd_echo},
    {"mem",      "physical memory stats",        cmd_mem},
    {"heap",     "kernel heap stats",            cmd_heap},
    {"uptime",   "time since boot",              cmd_uptime},
    {"sleep",    "sleep <ms>",                   cmd_sleep},
    {"selftest", "run kernel self tests",        cmd_selftest},
    {"linux", "run a static Linux x86-64 ELF",    cmd_linux},
    {"lxsys", "Linux syscalls not implemented yet (from the last run)", cmd_lxsys},
    {"bp",       "trigger breakpoint (int3)",    cmd_bp},
    {"crash",    "divide by zero -> exception",  cmd_crash},
    {"progs",    "list user programs",           cmd_progs},
    {"run",      "run <program> in ring 3",      cmd_run},
    {"disk",     "disk and filesystem info",     cmd_disk},
    {"fsck",     "check SaarFS integrity (read-only)", cmd_fsck},
    {"format",   "format yes  (erases disk)",    cmd_format},
    {"disks",    "disks  (disk state + write lock)", cmd_disks},
    {"install",  "install yes  (blank VM disk only)", cmd_install},
    {"ls",       "list files",                   cmd_ls},
    {"cat",      "cat <file>",                   cmd_cat},
    {"rodisk",   "rodisk [mount|umount N] FAT volumes (read-only)", cmd_rodisk},
    {"lsro",     "lsro <ro/vol/dir>",            cmd_lsro},
    {"catro",    "catro <ro/vol/file>",          cmd_catro},
    {"write",    "write <file> <text>",          cmd_write},
    {"mkdir",    "mkdir <folder>",               cmd_mkdir},
    {"rm",       "rm <file>",                    cmd_rm},
    {"appcheck", "appcheck <filename> (compatibility status)", cmd_appcheck},
    {"pkgcheck", "pkgcheck <stored .sapp> (validate package)", cmd_pkgcheck},
    {"pkginstall", "pkginstall <file.sapp> (validate + store)", cmd_pkginstall},
    {"pkglist",  "list installed packages",      cmd_pkglist},
    {"pkgrm",    "pkgrm <name> (remove package)", cmd_pkgrm},
    {"gui",      "graphics desktop demo",        cmd_gui},
    {"dhcp",     "configure IPv4 via DHCP (e1000)", cmd_dhcp},
    {"acpi",     "show ACPI FADT/MADT/battery info", cmd_acpi},
    {"beep",     "play 440Hz tone on AC97 audio",    cmd_beep},
    {"vdrv",     "virtual wifi/bt/printer/usb backends", cmd_vdrv},
    {"halt",     "stop the CPU",                 cmd_halt},
    {"reboot",   "reset the machine",            cmd_reboot},
};
#define NCMDS (sizeof(cmds) / sizeof(cmds[0]))

static void cmd_help(const char *a) {
    (void)a;
    for (size_t i = 0; i < NCMDS; i++) {
        kprintf("  %s", cmds[i].name);
        for (size_t k = strlen(cmds[i].name); k < 10; k++) kputc(' ');
        kprintf("- %s\n", cmds[i].help);
    }
}

void shell_run(void) {
    char line[128];
    kprintf("Type 'help' for commands.\n");
    for (;;) {
        vga_set_color(0x0A); kputs(OS_NAME "> "); vga_set_color(0x07);
        readline(line, sizeof(line));
        char *cmd = line; while (*cmd == ' ') cmd++;
        if (!*cmd) continue;
        char *arg = cmd; while (*arg && *arg != ' ') arg++;
        if (*arg) { *arg++ = 0; while (*arg == ' ') arg++; }
        bool found = false;
        for (size_t i = 0; i < NCMDS; i++) if (!strcmp(cmd, cmds[i].name)) { cmds[i].fn(arg); found = true; break; }
        if (!found) kprintf("unknown command: %s (try 'help')\n", cmd);
    }
}
