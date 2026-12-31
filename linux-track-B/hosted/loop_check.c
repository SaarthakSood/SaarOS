/* Checks the read-only disk API against a real (or mocked) loop device. Device = env LOOP_DEV (e.g. /dev/loop3 or loop3), default loop0.
 * Return codes: 0 ok, 1 no disks, 2 device not listed, 3 mount failed, 4 directory error, 5 hello.txt missing, 6 dir missing/not a dir,
 * 7 file read failed, 8 content mismatch, 9 unmount failed.
 * host_ro_readdir convention (real): 0 = entry returned, -1 = end of directory (or error). host_ro_read returns bytes read. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "loop_check_shim.h"

#define MAX_ENTRIES 128

static const char *base(const char *p) { const char *s = strrchr(p, '/'); return s ? s + 1 : p; }

int saaros_loop_check(void) {
    const char *env = getenv("LOOP_DEV"); char dev[32]; snprintf(dev, sizeof dev, "%s", base(env && *env ? env : "loop0"));
    int count = host_rodisk_count(); if (count <= 0) return 1;
    int idx = -1; svc_rodisk_t di;
    for (int i = 0; i < count; i++) if (host_rodisk_info(i, &di) && !strcmp(base(di.dev), dev)) { idx = i; break; }
    if (idx < 0) return 2;
    if (host_rodisk_mount(idx, true) != 0) return 3;
    int result = 0; bool hello = false, dir = false; char path[96], file[112];
    snprintf(path, sizeof path, "ro/%s/", dev); snprintf(file, sizeof file, "ro/%s/hello.txt", dev);
    int n = 0;
    for (; n < MAX_ENTRIES; n++) {
        vfs_dirent_t e; memset(&e, 0, sizeof e);
        if (host_ro_readdir(path, n, &e) != 0) break;
        if (!strcmp(e.name, "hello.txt") && !(e.flags & 1u)) hello = true;
        if (!strcmp(e.name, "dir") && (e.flags & 1u)) dir = true;
    }
    if (n == MAX_ENTRIES) result = 4;
    else if (!hello) result = 5;
    else if (!dir) result = 6;
    else {
        char buf[64] = { 0 }; int got = host_ro_read(file, 0, buf, sizeof buf);
        if (got < 0) result = 7; else if (got != 12 || memcmp(buf, "hello saaros", 12)) result = 8;
    }
    if (host_rodisk_unmount(idx) != 0) return 9;
    return result;
}
#ifdef SAAROS_LOOP_CHECK_MAIN
int main(void) { int r = saaros_loop_check(); printf("loop_check: %s (code %d)\n", r ? "FAIL" : "PASS", r); return r; }
#endif
