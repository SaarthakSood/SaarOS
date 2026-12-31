/* saaros-theme-policy: tiny root helper. The unprivileged desktop writes ONE line to /run/saaros-theme/request:
 *     SAART-POLICY1 #rrggbb
 * a systemd .path unit starts this helper, which validates it strictly and writes Brave's managed-policy file
 *     /etc/brave/policies/managed/saaros-theme.json   {"BrowserThemeColor":"#rrggbb","BrowserColorScheme":"dark"}
 * (supported Chromium policies: Brave re-reads them live and updates keep working; no browser files are patched).
 * It never reads anything but that 22-byte file, never follows symlinks, writes atomically and ignores everything else. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef THEME_POLICY_TEST                                        /* test build: other paths, no uid check */
#define REQ_PATH "build/tp/request"
#define POL_DIR  "build/tp/managed"
#else
#define REQ_PATH "/run/saaros-theme/request"
#define POL_DIR  "/etc/brave/policies/managed"
#endif
#define REQ_LEN 22                                              /* "SAART-POLICY1 #rrggbb\n" */
static int valid(const char *b) {
    if (memcmp(b, "SAART-POLICY1 #", 15)) return 0;
    for (int i = 15; i < 21; i++) if (!((b[i] >= '0' && b[i] <= '9') || (b[i] >= 'a' && b[i] <= 'f'))) return 0;
    return b[21] == '\n';
}
int main(void) {
    int fd = open(REQ_PATH, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) { fprintf(stderr, "no request\n"); return 1; }
    struct stat st; char b[REQ_LEN + 2];
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size != REQ_LEN) { fprintf(stderr, "bad request file\n"); return 2; }
#ifndef THEME_POLICY_TEST
    struct passwd *pw = getpwnam("saaros"); if (!pw || st.st_uid != pw->pw_uid) { fprintf(stderr, "request not owned by saaros\n"); return 3; }
#endif
    if (read(fd, b, sizeof b) != REQ_LEN || !valid(b)) { fprintf(stderr, "invalid request\n"); return 4; }
    close(fd);
    char col[8]; memcpy(col, b + 14, 7); col[7] = 0;
    char dir[] = POL_DIR; for (char *p = dir + 1; *p; p++) if (*p == '/') { *p = 0; mkdir(dir, 0755); *p = '/'; }
    if (mkdir(dir, 0755) && errno != EEXIST) { perror("mkdir"); return 5; }
    char tmp[256]; snprintf(tmp, sizeof tmp, "%s/.saaros-theme.XXXXXX", POL_DIR);
    int o = mkstemp(tmp); if (o < 0) { perror("mkstemp"); return 6; }
    char js[160]; int n = snprintf(js, sizeof js, "{\n  \"BrowserThemeColor\": \"%s\",\n  \"BrowserColorScheme\": \"dark\"\n}\n", col);
    if (write(o, js, (size_t)n) != n || fchmod(o, 0644) || fsync(o) || close(o)) { unlink(tmp); return 7; }
    char fin[256]; snprintf(fin, sizeof fin, "%s/saaros-theme.json", POL_DIR);
    if (rename(tmp, fin)) { unlink(tmp); perror("rename"); return 8; }
    return 0;
}
