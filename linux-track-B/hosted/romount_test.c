/* Unit test of the privilege split: root helper (romount_helper.c) and the unprivileged client (host_disks.c), over a real AF_UNIX socket,
 * with mock mount/umount (no root, nothing is mounted). Build: make romount-test */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include "romount.h"
#include "romount_helper.h"
#include "kernel.h"
#include "system.h"
int host_rodisk_count(void); int host_rodisk_mount(int, bool); int host_rodisk_unmount(int); bool host_rodisk_info(int, svc_rodisk_t *);
void host_disks_set_sysfs_root(const char *); void host_disks_set_helper_path(const char *); void host_disks_test_reset(void);
static int fails;
#define CHECK(c, m) do { if (c) printf("PASS %s\n", m); else { printf("FAIL %s\n", m); fails++; } } while (0)
static char logf_path[200]; static int fail_first_n;   /* mock: the first N filesystems are "not recognised" */
static int mock_mount(const char *s, const char *t, const char *fs, unsigned long fl, const void *d) {
    static int calls; FILE *f = fopen(logf_path, "a"); if (f) { fprintf(f, "mount %s %s %s %lx %s\n", s, t, fs, fl, d ? (const char *)d : "-"); fclose(f); }
    return ++calls <= fail_first_n ? -1 : 0;
}
static int mock_umount(const char *t) { FILE *f = fopen(logf_path, "a"); if (f) { fprintf(f, "umount %s\n", t); fclose(f); } return 0; }
static char sysdir[200], rodir[200], sock[200];
static void touch_part(const char *n) { char p[400]; snprintf(p, sizeof p, "%s/%s", sysdir, n); mkdir(p, 0755); strcat(p, "/partition"); close(open(p, O_CREAT | O_WRONLY, 0644)); char q[400]; snprintf(q, sizeof q, "%s/%s", sysdir, n); strcat(q, "/size"); FILE *f = fopen(q, "w"); fprintf(f, "204800\n"); fclose(f); }
static int ask_raw(const char *line) {   /* returns 0 = OK, else the ERR code */
    int fd = socket(AF_UNIX, SOCK_STREAM, 0); struct sockaddr_un a = { .sun_family = AF_UNIX }; strcpy(a.sun_path, sock);
    if (connect(fd, (struct sockaddr *)&a, sizeof a)) { close(fd); return -99; }
    (void)!write(fd, line, strlen(line)); char r[32] = { 0 }; ssize_t n = read(fd, r, 31); close(fd);
    if (n < 2) return -98; return !strncmp(r, "OK", 2) ? 0 : atoi(r + 4);
}
static int logcount(const char *what) { FILE *f = fopen(logf_path, "r"); if (!f) return 0; char l[400]; int c = 0; while (fgets(l, sizeof l, f)) if (strstr(l, what)) c++; fclose(f); return c; }
int main(void) {
    char base[] = "/tmp/saaros-romount-test.XXXXXX"; if (!mkdtemp(base)) return 2;
    snprintf(sysdir, sizeof sysdir, "%s/sys", base); snprintf(rodir, sizeof rodir, "%s/ro", base); snprintf(sock, sizeof sock, "%s/ctl.sock", base); snprintf(logf_path, sizeof logf_path, "%s/log", base);
    mkdir(sysdir, 0755); touch_part("sda1"); touch_part("nvme0n1p2"); { char p[300]; snprintf(p, sizeof p, "%s/sda", sysdir); mkdir(p, 0755); }   /* sda = whole disk: no 'partition' file */
    /* server process = the helper, with mocks */
    int ls = socket(AF_UNIX, SOCK_STREAM, 0); struct sockaddr_un a = { .sun_family = AF_UNIX }; strcpy(a.sun_path, sock);
    if (bind(ls, (struct sockaddr *)&a, sizeof a) || listen(ls, 8)) { perror("bind"); return 2; }
    pid_t pid = fork();
    if (pid == 0) { struct romount_env e = { sysdir, rodir, mock_mount, mock_umount, 0 };
        for (;;) { int c = accept(ls, NULL, NULL); if (c < 0) _exit(0); romount_serve(c, &e); close(c); } }
    /* 1. raw protocol, hostile input */
    CHECK(ask_raw("M sda1\n") == 0, "valid mount request -> OK");
    CHECK(logcount("mount /dev/sda1 ") == 1, "helper mounted /dev/sda1");
    { FILE *f = fopen(logf_path, "r"); char l[400]; (void)!fgets(l, sizeof l, f); fclose(f);
      char want[300]; snprintf(want, sizeof want, "mount /dev/sda1 %s/sda1 ext4 %lx noload\n", rodir, (unsigned long)RM_RO_FLAGS);
      CHECK(!strcmp(l, want), "target under ro root, fixed fs ext4 + noload, flags RDONLY|NOSUID|NODEV|NOEXEC"); }
    int before = logcount("mount ");
    CHECK(ask_raw("M ../etc/passwd\n") == 3, "path traversal refused");
    CHECK(ask_raw("M sda1/../sdb1\n") == 3, "slash in name refused");
    CHECK(ask_raw("M SDA1\n") == 3, "uppercase refused");
    CHECK(ask_raw("M sda\n") == 3, "name not ending in digit refused");
    CHECK(ask_raw("M sda1;reboot\n") == 3, "shell metacharacters refused");
    CHECK(ask_raw("M loop0\n") == 3, "loop device refused (no test switch)");
    CHECK(ask_raw("M dm-0\n") == 3, "device-mapper refused");
    CHECK(ask_raw("M sdz9\n") == 4, "well-formed but not a partition in sysfs refused");
    CHECK(ask_raw("X sda1\n") == 2 && ask_raw("M\n") == 2 && ask_raw("\n") == 2 && ask_raw("Msda1\n") == 2, "malformed requests refused");
    { char big[200]; memset(big, 'a', sizeof big - 2); big[0] = 'M'; big[1] = ' '; big[sizeof big - 2] = '\n'; big[sizeof big - 1] = 0; CHECK(ask_raw(big) == 1, "oversized line refused"); }
    CHECK(logcount("mount ") == before, "no mount() was attempted for any refused request");
    /* 2. umount + fs fallback */
    CHECK(ask_raw("U sda1\n") == 0 && logcount("umount ") == 1, "unmount request -> umount of the ro-root path only");
    fail_first_n = 0;
    /* 3. real client (host_disks.c) over the socket */
    host_disks_test_reset(); host_disks_set_sysfs_root(sysdir); host_disks_set_helper_path(sock);
    CHECK(host_rodisk_count() == 2, "client lists the 2 partitions from sysfs (whole disk excluded)");
    CHECK(host_rodisk_mount(0, false) < 0, "client: no opt-in -> refused locally, no request sent");
    int m0 = logcount("mount ");
    CHECK(host_rodisk_mount(0, true) == 0 && logcount("mount ") == m0 + 1, "client: opt-in mount goes through the helper");
    svc_rodisk_t inf; CHECK(host_rodisk_info(0, &inf) && inf.mounted == 1, "client: mounted state tracked");
    CHECK(host_rodisk_unmount(0) == 0 && host_rodisk_info(0, &inf) && inf.mounted == 0, "client: unmount through the helper");
    host_disks_set_helper_path("/nonexistent/saaros.sock");
    CHECK(host_rodisk_mount(1, true) < 0 && host_rodisk_info(1, &inf) && inf.mounted == 0, "client: helper unreachable -> clean failure, never mounts in-process");
    kill(pid, 15); waitpid(pid, NULL, 0);
    { char cmd[300]; snprintf(cmd, sizeof cmd, "rm -rf %s", base); (void)!system(cmd); }
    printf("romount test: %d failure(s)\n", fails); return fails != 0;
}
