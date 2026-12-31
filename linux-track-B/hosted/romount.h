/* Shared by the unprivileged desktop (host_disks.c, client) and the root mount helper (romount_helper.c).
 * The helper is the ONLY code that calls mount(2). The client may only ask "mount/unmount partition <name>": it can not choose
 * a path, a filesystem type, mount flags or mount data. Those live here, in one fixed table. */
#pragma once
#include <string.h>
#include <sys/mount.h>
#define RM_SOCK_PATH   "/run/saaros-mount/ctl.sock"
#define RM_RO_ROOT     "/run/saaros-ro"
#define RM_RO_FLAGS    (MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC)
#define RM_LINE_MAX    64
static const struct { const char *fs, *data; } rm_fslist[] = {
    { "ext4", "noload" }, { "vfat", NULL }, { "exfat", NULL }, { "ntfs3", NULL },
    { "iso9660", NULL }, { "btrfs", "rescue=nologreplay" }, { "xfs", "norecovery" } };
#define RM_NFS ((int)(sizeof rm_fslist / sizeof rm_fslist[0]))

/* partition device name: known disk prefix, lowercase letters and digits only, must end in a digit, < 16 chars.
 * allow_loop is a TEST-ONLY switch (SAAROS_TEST_ALLOW_LOOP=1), same meaning as in host_disks.c. */
static inline int rm_valid_dev(const char *s, int allow_loop) {
    static const char *const ok[] = { "sd", "nvme", "vd", "hd", "mmcblk", "xvd" };
    size_t n = strlen(s); if (n < 3 || n >= 16) return 0;
    for (size_t i = 0; i < n; i++) if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9'))) return 0;
    if (s[n - 1] < '0' || s[n - 1] > '9') return 0;
    for (unsigned k = 0; k < sizeof ok / sizeof *ok; k++) if (!strncmp(s, ok[k], strlen(ok[k]))) return 1;
    return allow_loop && !strncmp(s, "loop", 4);
}
