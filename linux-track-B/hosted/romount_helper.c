/* saaros-romount: the only privileged part of the hosted desktop. Runs as root, one connection per process (systemd socket
 * activation, Accept=yes, fd 0 = the connection). Protocol: one line "M <dev>\n" (mount read-only) or "U <dev>\n" (unmount),
 * answer "OK\n" or "ERR <code>\n". It validates the name, requires /sys/class/block/<dev>/partition, mounts only under RM_RO_ROOT with
 * the fixed flags/filesystems from romount.h, and never writes to the device (read-only, no journal replay). */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <sys/stat.h>
#include "romount.h"
#include "romount_helper.h"

int romount_serve(int fd, const struct romount_env *e) {
    char line[RM_LINE_MAX + 1]; int n = 0;
    while (n < RM_LINE_MAX) { char c; ssize_t r = read(fd, &c, 1); if (r <= 0) return -1; if (c == '\n') break; line[n++] = c; }
    if (n >= RM_LINE_MAX) return reply(fd, "ERR 1\n");                 /* too long */
    line[n] = 0;
    if (n < 3 || line[1] != ' ' || (line[0] != 'M' && line[0] != 'U')) return reply(fd, "ERR 2\n");   /* bad request */
    const char *dev = line + 2;
    if (!rm_valid_dev(dev, e->allow_loop)) return reply(fd, "ERR 3\n");  /* bad device name */
    char p[300]; snprintf(p, sizeof p, "%s/%s/partition", e->sysfs, dev);
    if (access(p, F_OK) && !(e->allow_loop && !strncmp(dev, "loop", 4))) return reply(fd, "ERR 4\n");   /* not a partition */
    char src[40], tgt[300]; snprintf(src, sizeof src, "/dev/%s", dev); snprintf(tgt, sizeof tgt, "%s/%s", e->ro_root, dev);
    if (line[0] == 'U') return reply(fd, e->umount_fn(tgt) == 0 ? "OK\n" : "ERR 6\n");
    mkdir(e->ro_root, 0755); mkdir(tgt, 0755);
    for (int k = 0; k < RM_NFS; k++)
        if (e->mount_fn(src, tgt, rm_fslist[k].fs, RM_RO_FLAGS, rm_fslist[k].data) == 0) return reply(fd, "OK\n");
    return reply(fd, "ERR 5\n");                                        /* no known filesystem */
}

#ifdef ROMOUNT_MAIN
int main(void) {
    struct romount_env e = { "/sys/class/block", RM_RO_ROOT, mount, umount, getenv("SAAROS_TEST_ALLOW_LOOP") != NULL && !strcmp(getenv("SAAROS_TEST_ALLOW_LOOP"), "1") };
    return romount_serve(0, &e) == 0 ? 0 : 1;
}
#endif
