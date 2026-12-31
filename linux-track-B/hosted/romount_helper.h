#pragma once
#include <unistd.h>
#include <string.h>
struct romount_env {
    const char *sysfs, *ro_root;
    int (*mount_fn)(const char *, const char *, const char *, unsigned long, const void *);
    int (*umount_fn)(const char *);
    int allow_loop;
};
static inline int reply(int fd, const char *s) { size_t l = strlen(s); return write(fd, s, l) == (ssize_t)l ? 0 : -1; }
int romount_serve(int fd, const struct romount_env *e);
