#pragma once
#include <sys/types.h>
struct pkg_env {
    const char *catalog;                                      /* store.tsv */
    const char *installed_dir;                                /* /var/lib/flatpak/app */
    int (*run)(const char *const *argv);                      /* run a program (no shell), returns exit status */
};
int pkg_serve(int fd, const struct pkg_env *e);               /* one request on a connected socket */
int pkg_valid_id(const char *id);
int pkg_in_catalog(const char *catalog, const char *id);
