/* Host-only stub for the kernel's read-only external-volume backend.
 * These tests exercise SaarFS/RAM VFS paths; no host disk is mounted. */
#include "system.h"

bool host_ro_path(const char *path) {
    if (!path) return false;
    while (*path == '/') path++;
    return path[0] == 'r' && path[1] == 'o' && (path[2] == '/' || path[2] == '\0');
}

int host_ro_stat(const char *path, uint32_t *size, bool *is_dir) {
    (void)path; (void)size; (void)is_dir;
    return -1;
}

int host_ro_readdir(const char *path, int idx, vfs_dirent_t *out) {
    (void)path; (void)idx; (void)out;
    return -1;
}

int host_ro_read(const char *path, uint32_t off, void *buf, uint32_t max) {
    (void)path; (void)off; (void)buf; (void)max;
    return -1;
}
