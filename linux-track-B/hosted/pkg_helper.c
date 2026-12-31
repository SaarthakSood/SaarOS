/* saaros-pkg: the only privileged part of the app store. Root, socket activated (Accept=yes), one request per process.
 * Request lines:  "I <flatpak-id>"  install   |  "R <flatpak-id>"  remove   |  "L"  list installed ids (one per line, then OK)
 * Only ids listed in the catalog (store.tsv) are accepted; the command line is fixed (no shell, no user-supplied options or remotes). */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/wait.h>
#include "pkg_helper.h"
#define LINE_MAX_PKG 160
static int say(int fd, const char *s) { size_t l = strlen(s); return write(fd, s, l) == (ssize_t)l ? 0 : -1; }
int pkg_valid_id(const char *id) {                                  /* reverse-DNS: >= 2 dots-separated parts of [A-Za-z0-9_-], total < 100 */
    size_t n = strlen(id); if (n < 5 || n > 100) return 0; int parts = 1;
    for (size_t i = 0; i < n; i++) {
        char c = id[i];
        if (c == '.') { if (i == 0 || id[i - 1] == '.' || i == n - 1) return 0; parts++; }
        else if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return 0;
    }
    return parts >= 3;
}
int pkg_in_catalog(const char *catalog, const char *id) {
    FILE *f = fopen(catalog, "r"); if (!f) return 0; char l[512]; size_t n = strlen(id); int ok = 0;
    while (fgets(l, sizeof l, f)) if (l[0] != '#' && !strncmp(l, id, n) && l[n] == '\t') { ok = 1; break; }
    fclose(f); return ok;
}
int pkg_serve(int fd, const struct pkg_env *e) {
    char line[LINE_MAX_PKG + 1]; int n = 0;
    while (n < LINE_MAX_PKG) { char c; ssize_t r = read(fd, &c, 1); if (r <= 0) return -1; if (c == '\n') break; line[n++] = c; }
    if (n >= LINE_MAX_PKG) return say(fd, "ERR 1\n");
    line[n] = 0;
    if (!strcmp(line, "L")) {
        DIR *d = opendir(e->installed_dir);
        if (d) { struct dirent *de; while ((de = readdir(d))) if (pkg_valid_id(de->d_name)) { say(fd, de->d_name); say(fd, "\n"); } closedir(d); }
        return say(fd, "OK\n");
    }
    if (n < 3 || line[1] != ' ' || (line[0] != 'I' && line[0] != 'R')) return say(fd, "ERR 2\n");
    const char *id = line + 2;
    if (!pkg_valid_id(id)) return say(fd, "ERR 3\n");
    if (!pkg_in_catalog(e->catalog, id)) return say(fd, "ERR 4\n");                /* not an offered app */
    const char *iargv[] = { "flatpak", "--system", "install", "-y", "--noninteractive", "--or-update", "flathub", id, NULL };
    const char *rargv[] = { "flatpak", "--system", "uninstall", "-y", "--noninteractive", id, NULL };
    int rc = e->run(line[0] == 'I' ? iargv : rargv);
    return say(fd, rc == 0 ? "OK\n" : "ERR 5\n");
}
__attribute__((unused)) static int run_exec(const char *const *argv) {
    pid_t p = fork(); if (p < 0) return -1;
    if (p == 0) { setenv("PATH", "/usr/bin:/bin", 1); setenv("LC_ALL", "C", 1); execvp(argv[0], (char *const *)argv); _exit(127); }
    int st = 0; waitpid(p, &st, 0); return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}
#ifdef PKG_MAIN
#include <sys/socket.h>
#include <sys/un.h>
#define PKG_SOCK "/run/saaros-pkg/ctl.sock"
static int client(const char *op, const char *id) {                 /* saaros-pkg client install|remove <id> | list */
    char q[LINE_MAX_PKG]; snprintf(q, sizeof q, !strcmp(op, "list") ? "L\n" : "%c %s\n", !strcmp(op, "install") ? 'I' : 'R', id ? id : "");
    int fd = socket(AF_UNIX, SOCK_STREAM, 0); struct sockaddr_un a = { .sun_family = AF_UNIX }; strcpy(a.sun_path, PKG_SOCK);
    if (connect(fd, (struct sockaddr *)&a, sizeof a)) { fprintf(stderr, "saaros-pkg: helper not reachable\n"); return 3; }
    if (write(fd, q, strlen(q)) < 0) return 3;
    char buf[4096]; ssize_t r; size_t tot = 0; char last[32] = "";
    while ((r = read(fd, buf, sizeof buf)) > 0) { fwrite(buf, 1, (size_t)r, stdout); tot += (size_t)r; if (r >= 4) memcpy(last, buf + r - 4, 4), last[4] = 0; }
    return tot >= 3 && !strstr(last, "ERR") ? 0 : 1;
}
int main(int argc, char **argv) {
    if (argc >= 2 && !strcmp(argv[1], "client")) return argc >= 3 ? client(argv[2], argc > 3 ? argv[3] : NULL) : 2;
    struct pkg_env e = { "/usr/local/share/saaros/store.tsv", "/var/lib/flatpak/app", run_exec };   /* systemd: fd 0 = connection */
    return pkg_serve(0, &e) == 0 ? 0 : 1;
}
#endif
