/* Optional READ-ONLY access to other disks/USB sticks (Track B hosted desktop).
 * Rules: nothing is mounted unless the caller passes explicit_opt_in; every mount is MS_RDONLY|NOSUID|NODEV|NOEXEC (+ no journal replay,
 * so even ext4/xfs/btrfs are not touched); there is NO write, create, delete or rename path to this tree; paths with "..", symlinks and
 * special files are refused, so nothing outside the mounted disk can be read through it. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/un.h>
#include "romount.h"
#undef strstr
#include "kernel.h"
#include "system.h"

typedef int (*host_mount_fn)(const char *source, const char *target, const char *fstype, unsigned long flags, const void *data);
typedef int (*host_umount_fn)(const char *target);
#define MAXD 32
#define RO_FLAGS (MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC)

static char sysfs_root[256] = "/sys/class/block";
static char ro_root[256] = RM_RO_ROOT;                              /* root-owned, created by the helper */
static char helper_sock[256] = RM_SOCK_PATH;
static int use_helper = 1;                                          /* normal: mount(2) is done by the root helper, never by this process */
static host_mount_fn do_mount = mount;
static host_umount_fn do_umount = umount;
static struct { char dev[16]; uint32_t mib; int mounted; } d[MAXD]; static int nd;

void host_disks_set_sysfs_root(const char *p) { snprintf(sysfs_root, sizeof sysfs_root, "%s", p); }
void host_disks_set_ro_root(const char *p) { snprintf(ro_root, sizeof ro_root, "%s", p); }
void host_disks_set_mount_hooks(host_mount_fn m, host_umount_fn u) { do_mount = m ? m : mount; do_umount = u ? u : umount; use_helper = (m || u) ? 0 : 1; }
void host_disks_set_helper_path(const char *p) { snprintf(helper_sock, sizeof helper_sock, "%s", p); use_helper = 1; }
/* DIRECT mode (euid 0 only, e.g. tools/loop_mount_test.sh): call mount(2) in-process. Never used by the desktop service (it is not root). */
static void direct_if_root(void) { const char *v = getenv("SAAROS_ROMOUNT_DIRECT"); if (v && !strcmp(v, "1") && geteuid() == 0) use_helper = 0; }
/* ask the helper: op 'M' or 'U'. 0 = done, -2 = refused/failed, -3 = helper not reachable */
static int helper_call(char op, const char *dev) {
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0); if (fd < 0) return -3;
    struct sockaddr_un a; memset(&a, 0, sizeof a); a.sun_family = AF_UNIX; snprintf(a.sun_path, sizeof a.sun_path, "%s", helper_sock);
    if (connect(fd, (struct sockaddr *)&a, sizeof a) != 0) { close(fd); return -3; }
    char q[RM_LINE_MAX]; int n = snprintf(q, sizeof q, "%c %s\n", op, dev);
    char r[32]; ssize_t got = -1;
    if (write(fd, q, (size_t)n) == n) got = read(fd, r, sizeof r - 1);
    close(fd);
    if (got < 2) return -3;
    r[got] = 0; return !strncmp(r, "OK", 2) ? 0 : -2;
}
void host_disks_test_reset(void) {
    snprintf(sysfs_root, sizeof sysfs_root, "/sys/class/block"); snprintf(ro_root, sizeof ro_root, "%s", RM_RO_ROOT);
    snprintf(helper_sock, sizeof helper_sock, "%s", RM_SOCK_PATH); use_helper = 1;
    do_mount = mount; do_umount = umount; nd = 0;
}

/* TEST-ONLY override: SAAROS_TEST_ALLOW_LOOP=1 makes loop devices (partitions or whole devices) candidates. Never set it in production.
 * It only affects the candidate decision; mount flags and every other check are unchanged. */
static bool allow_loop(void) { const char *v = getenv("SAAROS_TEST_ALLOW_LOOP"); return v && !strcmp(v, "1"); }
static bool wanted(const char *n) {
    static const char *ok[] = { "sd", "nvme", "vd", "hd", "mmcblk", "xvd" };
    for (unsigned i = 0; i < sizeof ok / sizeof *ok; i++) if (!strncmp(n, ok[i], strlen(ok[i]))) return true;
    if (allow_loop() && !strncmp(n, "loop", 4)) return true;
    return false;                                                  /* loop, ram, zram, sr, dm-, md ... are not candidates */
}
static int cmp(const void *a, const void *b) { return strcmp(((const char *)a), ((const char *)b)); }

int host_rodisk_count(void) {
    struct { char dev[16]; uint32_t mib; int mounted; } nw[MAXD]; int nn = 0;
    DIR *dir = opendir(sysfs_root); if (!dir) { return nd; }
    char names[MAXD][16]; int k = 0; struct dirent *e;
    while ((e = readdir(dir)) && k < MAXD) {
        if (e->d_name[0] == '.' || strlen(e->d_name) >= 16 || !wanted(e->d_name)) continue;
        char p[600]; snprintf(p, sizeof p, "%s/%s/partition", sysfs_root, e->d_name);
        if (access(p, F_OK) && !(allow_loop() && !strncmp(e->d_name, "loop", 4))) continue;                             /* whole disks are not offered: only partitions */
        snprintf(names[k++], 16, "%s", e->d_name);
    }
    closedir(dir);
    qsort(names, k, 16, cmp);
    for (int i = 0; i < k; i++) {
        char p[600]; if (snprintf(p, sizeof p, "%s/%s/size", sysfs_root, names[i]) >= (int)sizeof p) continue;
        FILE *f = fopen(p, "r"); unsigned long long sec = 0; if (f) { if (fscanf(f, "%llu", &sec) != 1) sec = 0; fclose(f); }
        size_t dl = strlen(names[i]); if (dl > 15) dl = 15; memcpy(nw[nn].dev, names[i], dl); nw[nn].dev[dl] = '\0'; nw[nn].mib = (uint32_t)(sec * 512 / 1048576); nw[nn].mounted = 0;
        for (int j = 0; j < nd; j++) if (!strcmp(d[j].dev, names[i])) nw[nn].mounted = d[j].mounted;   /* keep mount state across rescans */
        nn++;
    }
    memcpy(d, nw, sizeof nw); nd = nn; return nd;
}
bool host_rodisk_info(int i, svc_rodisk_t *o) {
    if (i < 0 || i >= nd) return false;
    memset(o, 0, sizeof *o); snprintf(o->dev, sizeof o->dev, "%s", d[i].dev); snprintf(o->label, sizeof o->label, "%s", d[i].dev);
    o->size_mib = d[i].mib; o->mounted = d[i].mounted; return true;
}
int host_rodisk_mount(int i, bool opt_in) {
    if (!opt_in || i < 0 || i >= nd) return -1;                    /* never without an explicit user action */
    if (d[i].mounted) return 0;
    direct_if_root();
    if (use_helper) { if (helper_call('M', d[i].dev) != 0) return -2; d[i].mounted = 1; return 0; }
    char src[40], tgt[300]; snprintf(src, sizeof src, "/dev/%s", d[i].dev); snprintf(tgt, sizeof tgt, "%s/%s", ro_root, d[i].dev);
    mkdir(ro_root, 0755); mkdir(tgt, 0755);
    for (int k = 0; k < RM_NFS; k++)
        if (do_mount(src, tgt, rm_fslist[k].fs, RO_FLAGS, rm_fslist[k].data) == 0) { d[i].mounted = 1; return 0; }
    return -2;
}
int host_rodisk_unmount(int i) {
    if (i < 0 || i >= nd || !d[i].mounted) return -1;
    direct_if_root();
    if (use_helper) { if (helper_call('U', d[i].dev) != 0) return -2; d[i].mounted = 0; return 0; }
    char tgt[300]; snprintf(tgt, sizeof tgt, "%s/%s", ro_root, d[i].dev);
    if (do_umount(tgt) != 0) return -2;
    d[i].mounted = 0; return 0;
}

/* ---- the read-only tree: "ro/<disk>/<dir>/<file>" ---- */
bool host_ro_path(const char *p) { while (*p == '/') p++; return !strncmp(p, "ro", 2) && (p[2] == 0 || p[2] == '/'); }

/* open the target without ever following a symlink; returns fd (file or dir) or -1. Rejects "..", non-ro paths, special files. */
static int ro_open(const char *path, bool want_dir_only, struct stat *st) {
    if (!path || !host_ro_path(path)) return -1;
    while (*path == '/') path++;
    path += 2;
    int fd = open(ro_root, O_RDONLY | O_DIRECTORY | O_CLOEXEC); if (fd < 0) return -1;
    char comp[256];
    while (*path) {
        while (*path == '/') path++;
        if (!*path) break;
        size_t n = strcspn(path, "/"); if (n == 0 || n >= sizeof comp) { close(fd); return -1; }
        memcpy(comp, path, n); comp[n] = 0; path += n;
        if (!strcmp(comp, "..") || !strcmp(comp, ".")) { close(fd); return -1; }
        int nf = openat(fd, comp, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC); close(fd);       /* O_NOFOLLOW: a symlink makes this fail */
        if (nf < 0) return -1; fd = nf;
        if (fstat(fd, st) || (!S_ISDIR(st->st_mode) && !S_ISREG(st->st_mode))) { close(fd); return -1; }
        if (*path && !S_ISDIR(st->st_mode)) { close(fd); return -1; }
    }
    if (fstat(fd, st) || (!S_ISDIR(st->st_mode) && !S_ISREG(st->st_mode)) || (want_dir_only && !S_ISDIR(st->st_mode))) { close(fd); return -1; }
    return fd;
}
int host_ro_stat(const char *path, uint32_t *size, bool *is_dir) {
    struct stat st; int fd = ro_open(path, false, &st); if (fd < 0) return -1; close(fd);
    if (size) *size = st.st_size > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)st.st_size;
    if (is_dir) *is_dir = S_ISDIR(st.st_mode); return 0;
}
int host_ro_readdir(const char *path, int idx, vfs_dirent_t *out) {
    struct stat st; int fd = ro_open(path, true, &st); if (fd < 0 || idx < 0) { if (fd >= 0) close(fd); return -1; }
    DIR *dir = fdopendir(fd); if (!dir) { close(fd); return -1; }
    static char names[512][32]; int n = 0; struct dirent *e;
    while ((e = readdir(dir)) && n < 512) {
        if (e->d_name[0] == '.' && (!e->d_name[1] || (e->d_name[1] == '.' && !e->d_name[2]))) continue;
        struct stat es; if (fstatat(dirfd(dir), e->d_name, &es, AT_SYMLINK_NOFOLLOW)) continue;
        if (!S_ISDIR(es.st_mode) && !S_ISREG(es.st_mode)) continue;                      /* symlinks and special files are invisible */
        size_t dn = strlen(e->d_name); if (dn > 31) continue;   /* does not fit vfs_dirent_t.name: a cut name fails fstatat, which ended the whole listing */
        memcpy(names[n], e->d_name, dn + 1); n++;
    }
    qsort(names, n, 32, cmp);
    int rc = -1;
    if (idx < n) {
        struct stat es; memset(out, 0, sizeof *out); snprintf(out->name, sizeof out->name, "%s", names[idx]);
        if (!fstatat(dirfd(dir), names[idx], &es, AT_SYMLINK_NOFOLLOW)) { out->flags = S_ISDIR(es.st_mode) ? 1u : 0u; out->size = S_ISDIR(es.st_mode) ? 0 : (es.st_size > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)es.st_size); rc = 0; }
    }
    closedir(dir); return rc;
}
int host_ro_read(const char *path, uint32_t off, void *buf, uint32_t max) {
    struct stat st; int fd = ro_open(path, false, &st); if (fd < 0) return -1;
    if (S_ISDIR(st.st_mode)) { close(fd); return -1; }
    int fl = fcntl(fd, F_GETFL); fcntl(fd, F_SETFL, fl & ~O_NONBLOCK);
    ssize_t r = pread(fd, buf, max, off); close(fd); return r < 0 ? -1 : (int)r;
}
