#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/mount.h>
#include <fcntl.h>
#undef strstr
#include "kernel.h"
#include "system.h"

typedef int (*host_mount_fn)(const char *source, const char *target,
                             const char *fstype, unsigned long mountflags,
                             const void *data);
typedef int (*host_umount_fn)(const char *target);
void host_disks_set_sysfs_root(const char *path);
void host_disks_set_ro_root(const char *path);
void host_disks_set_mount_hooks(host_mount_fn mfn, host_umount_fn ufn);
void host_disks_test_reset(void);

static int fails;
#define CHECK(c, m) do { \
    if (c) printf("PASS %s\n", m); \
    else { printf("FAIL %s\n", m); fails++; } \
} while (0)

static int g_mount_calls, g_umount_calls;
static char g_last_src[256], g_last_tgt[256], g_last_utgt[256];
static unsigned long g_last_flags;

static int mock_mount(const char *source, const char *target,
                      const char *fstype, unsigned long mountflags,
                      const void *data) {
    (void)fstype; (void)data;
    g_mount_calls++;
    snprintf(g_last_src, sizeof g_last_src, "%s", source ? source : "");
    snprintf(g_last_tgt, sizeof g_last_tgt, "%s", target ? target : "");
    g_last_flags = mountflags;
    return 0;
}

static int mock_umount(const char *target) {
    g_umount_calls++;
    snprintf(g_last_utgt, sizeof g_last_utgt, "%s", target ? target : "");
    return 0;
}

static void write_text(const char *path, const char *txt) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        size_t len = strlen(txt);
        (void)write(fd, txt, len);
        close(fd);
    }
}

static void mk_sysfs_dev(const char *root, const char *name, bool is_part, const char *sectors) {
    char d[512], p[512];
    snprintf(d, sizeof d, "%s/%s", root, name);
    mkdir(d, 0755);
    if (is_part) {
        snprintf(p, sizeof p, "%s/partition", d);
        write_text(p, "1\n");
    }
    if (sectors) {
        snprintf(p, sizeof p, "%s/size", d);
        write_text(p, sectors);
    }
}

int main(void) {
    char sys_dir[] = "/tmp/saaros_test_sysfs_XXXXXX";
    char ro_dir[] = "/tmp/saaros_test_ro_XXXXXX";
    char sec_dir[] = "/tmp/saaros_test_sec_XXXXXX";

    if (!mkdtemp(sys_dir) || !mkdtemp(ro_dir) || !mkdtemp(sec_dir)) {
        perror("mkdtemp");
        return 1;
    }

    /* 1. Partition scanner test */
    mk_sysfs_dev(sys_dir, "loop0", true, "20480\n");
    mk_sysfs_dev(sys_dir, "ram0", true, "20480\n");
    mk_sysfs_dev(sys_dir, "zram0", true, "20480\n");
    mk_sysfs_dev(sys_dir, "sr0", true, "20480\n");
    mk_sysfs_dev(sys_dir, "sda", false, "1048576\n");
    mk_sysfs_dev(sys_dir, "nvme0n1", false, "2097152\n");
    mk_sysfs_dev(sys_dir, "sda1", true, "204800\n");
    mk_sysfs_dev(sys_dir, "nvme0n1p1", true, "524288\n");

    host_disks_test_reset();
    host_disks_set_sysfs_root(sys_dir);
    host_disks_set_mount_hooks(mock_mount, mock_umount);

    int cnt = host_rodisk_count();
    CHECK(cnt == 2, "scanner ignores loop/ram/zram/sr & whole disks, accepts sda1 + nvme0n1p1");

    svc_rodisk_t d0, d1, dbad;
    memset(&d0, 0, sizeof d0);
    memset(&d1, 0, sizeof d1);
    CHECK(host_rodisk_info(0, &d0) && strcmp(d0.dev, "nvme0n1p1") == 0 && d0.size_mib == 256 && d0.mounted == 0,
          "disk 0 is nvme0n1p1 (256 MiB, unmounted)");
    CHECK(host_rodisk_info(1, &d1) && strcmp(d1.dev, "sda1") == 0 && d1.size_mib == 100 && d1.mounted == 0,
          "disk 1 is sda1 (100 MiB, unmounted)");
    CHECK(!host_rodisk_info(-1, &dbad) && !host_rodisk_info(2, &dbad),
          "out-of-range host_rodisk_info returns false");

    /* 2. Opt-in & mount flags test */
    CHECK(host_rodisk_mount(0, false) < 0 && g_mount_calls == 0,
          "host_rodisk_mount(0, false) refused without invoking mount");

    unsigned long expected_flags = MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC;
    CHECK(host_rodisk_mount(1, true) == 0 && g_mount_calls == 1,
          "host_rodisk_mount(1, true) succeeds via test hook");
    CHECK(strcmp(g_last_src, "/dev/sda1") == 0 && strcmp(g_last_tgt, "/run/saaros-ro/sda1") == 0,
          "mount source=/dev/sda1 target=/run/saaros-ro/sda1");
    CHECK(g_last_flags == expected_flags,
          "mount flags strictly MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC");
    CHECK(host_rodisk_info(1, &d1) && d1.mounted == 1,
          "mounted flag becomes 1 after mount");
    CHECK(host_rodisk_unmount(1) == 0 && g_umount_calls == 1 && strcmp(g_last_utgt, "/run/saaros-ro/sda1") == 0,
          "host_rodisk_unmount(1) unmounts /run/saaros-ro/sda1");
    CHECK(host_rodisk_info(1, &d1) && d1.mounted == 0,
          "mounted flag becomes 0 after unmount");
    CHECK(host_rodisk_mount(-1, true) < 0 && host_rodisk_mount(99, true) < 0,
          "out-of-range mount refused");

    /* 3. RO filesystem tree tests */
    char p[512], p2[512];
    snprintf(p, sizeof p, "%s/sda1", ro_dir);
    mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/sda1/alpha.txt", ro_dir);
    write_text(p, "Hello, SaarOS read-only world!");
    snprintf(p, sizeof p, "%s/sda1/sub", ro_dir);
    mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/sda1/sub/deep.bin", ro_dir);
    write_text(p, "0123456789ABCDEF");

    /* Secret outside files + symlinks inside ro_dir */
    snprintf(p, sizeof p, "%s/secret.txt", sec_dir);
    write_text(p, "TOP_SECRET");
    snprintf(p2, sizeof p2, "%s/sda1/sym_file", ro_dir);
    (void)symlink(p, p2);
    snprintf(p2, sizeof p2, "%s/sda1/sym_dir", ro_dir);
    (void)symlink(sec_dir, p2);

    host_disks_set_ro_root(ro_dir);

    vfs_dirent_t de;
    CHECK(host_ro_readdir("ro/", 0, &de) == 0 && strcmp(de.name, "sda1") == 0 && (de.flags & 1u) == 1u,
          "host_ro_readdir(ro/) lists sda1 dir");
    CHECK(host_ro_readdir("ro/", 1, &de) < 0,
          "host_ro_readdir(ro/, 1) ends");
    CHECK(host_ro_readdir("ro/sda1", 0, &de) == 0 && strcmp(de.name, "alpha.txt") == 0 && de.size == 30 && (de.flags & 1u) == 0u,
          "host_ro_readdir(ro/sda1, 0) lists alpha.txt");
    CHECK(host_ro_readdir("ro/sda1", 1, &de) == 0 && strcmp(de.name, "sub") == 0 && (de.flags & 1u) == 1u,
          "host_ro_readdir(ro/sda1, 1) lists sub dir");
    CHECK(host_ro_readdir("ro/sda1", 2, &de) < 0,
          "host_ro_readdir(ro/sda1, 2) ends");

    uint32_t sz = 999;
    bool is_dir = false;
    CHECK(host_ro_stat("ro/sda1", &sz, &is_dir) == 0 && is_dir,
          "host_ro_stat(ro/sda1) reports directory");
    CHECK(host_ro_stat("ro/sda1/alpha.txt", &sz, &is_dir) == 0 && !is_dir && sz == 30,
          "host_ro_stat(ro/sda1/alpha.txt) reports 30-byte file");
    CHECK(host_ro_stat("ro/sda1/sub/deep.bin", &sz, &is_dir) == 0 && !is_dir && sz == 16,
          "host_ro_stat(ro/sda1/sub/deep.bin) reports 16-byte file");
    CHECK(host_ro_stat("ro/sda1/missing.txt", &sz, &is_dir) < 0,
          "host_ro_stat on missing file returns < 0");

    char buf[64];
    memset(buf, 0, sizeof buf);
    CHECK(host_ro_read("ro/sda1/alpha.txt", 0, buf, 5) == 5 && memcmp(buf, "Hello", 5) == 0,
          "host_ro_read offset 0 len 5");
    CHECK(host_ro_read("ro/sda1/alpha.txt", 7, buf, 6) == 6 && memcmp(buf, "SaarOS", 6) == 0,
          "host_ro_read offset 7 len 6");
    CHECK(host_ro_read("ro/sda1/alpha.txt", 24, buf, 32) == 6 && memcmp(buf, "world!", 6) == 0,
          "host_ro_read clamps at EOF");
    CHECK(host_ro_read("ro/sda1/alpha.txt", 30, buf, 10) == 0 && host_ro_read("ro/sda1/alpha.txt", 100, buf, 10) == 0,
          "host_ro_read at/past EOF returns 0");
    CHECK(host_ro_read("ro/sda1/sub", 0, buf, 10) < 0,
          "host_ro_read on directory returns < 0");

    /* 4. Path traversal & symlink escape */
    CHECK(host_ro_stat("ro/../etc/passwd", &sz, &is_dir) < 0 &&
          host_ro_readdir("ro/../etc", 0, &de) < 0 &&
          host_ro_read("ro/../etc/passwd", 0, buf, 16) < 0,
          "rejects ro/../etc/passwd across stat/readdir/read");
    CHECK(host_ro_stat("ro/sda1/../secret", &sz, &is_dir) < 0 &&
          host_ro_readdir("ro/sda1/..", 0, &de) < 0 &&
          host_ro_read("ro/sda1/../secret", 0, buf, 16) < 0,
          "rejects ro/sda1/../secret across stat/readdir/read");
    CHECK(host_ro_stat("/etc/passwd", &sz, &is_dir) < 0 &&
          host_ro_read("etc/passwd", 0, buf, 16) < 0,
          "rejects non-ro paths");
    CHECK(host_ro_stat("ro/sda1/sym_file", &sz, &is_dir) < 0 &&
          host_ro_read("ro/sda1/sym_file", 0, buf, 16) < 0 &&
          host_ro_readdir("ro/sda1/sym_dir", 0, &de) < 0 &&
          host_ro_stat("ro/sda1/sym_dir/secret.txt", &sz, &is_dir) < 0 &&
          host_ro_read("ro/sda1/sym_dir/secret.txt", 0, buf, 16) < 0,
          "rejects symlink escape across stat/readdir/read");

    /* 5. A name too long for vfs_dirent_t must not cut the listing short */
    {
        char lp[1024];
        snprintf(lp, sizeof lp, "%s/sda1/0_this_file_name_is_longer_than_31_bytes.txt", ro_dir);
        FILE *lf = fopen(lp, "w"); if (lf) fclose(lf);
        int seen_alpha = 0;
        for (int i = 0; i < 64 && host_ro_readdir("ro/sda1", i, &de) == 0; i++) if (!strcmp(de.name, "alpha.txt")) seen_alpha = 1;
        CHECK(lf && seen_alpha, "long file name does not end the directory listing");
    }

    /* Cleanup temp trees */
    char cmd[1024];
    snprintf(cmd, sizeof cmd, "rm -rf '%s' '%s' '%s'", sys_dir, ro_dir, sec_dir);
    (void)system(cmd);
    host_disks_test_reset();

    printf("host_disks test: %d failure(s)\n", fails);
    return fails != 0;
}
