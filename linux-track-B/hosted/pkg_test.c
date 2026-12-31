/* Unit test of the app-store helper protocol with a mock "flatpak" (nothing is installed). */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include "pkg_helper.h"
static int fails, nruns; static char lastcmd[600];
#define CHECK(c, m) do { if (c) printf("PASS %s\n", m); else { printf("FAIL %s\n", m); fails++; } } while (0)
static int mock_run(const char *const *argv) { nruns++; lastcmd[0] = 0; for (int i = 0; argv[i]; i++) { strcat(lastcmd, argv[i]); strcat(lastcmd, " "); } return strstr(lastcmd, "fail.app.X") ? 1 : 0; }
static char cat[200], inst[200];
static char *ask(const char *req, char *out, size_t cap) {
    int sv[2]; socketpair(AF_UNIX, SOCK_STREAM, 0, sv); struct pkg_env e = { cat, inst, mock_run };
    (void)!write(sv[0], req, strlen(req)); shutdown(sv[0], SHUT_WR); pkg_serve(sv[1], &e); close(sv[1]);
    ssize_t n = read(sv[0], out, cap - 1); out[n < 0 ? 0 : n] = 0; close(sv[0]); return out;
}
int main(void) {
    char base[] = "/tmp/saaros-pkg-test.XXXXXX"; if (!mkdtemp(base)) return 2; snprintf(cat, sizeof cat, "%s/store.tsv", base); snprintf(inst, sizeof inst, "%s/app", base); mkdir(inst, 0755);
    FILE *f = fopen(cat, "w"); fputs("# c\norg.videolan.VLC\tVLC\tMedia\tplayer\norg.gimp.GIMP\tGIMP\tGraphics\timg\nfail.app.X\tF\tX\tfails\n", f); fclose(f);
    char o[1024];
    CHECK(!strcmp(ask("I org.videolan.VLC\n", o, sizeof o), "OK\n") && nruns == 1, "install catalog app -> OK");
    CHECK(!strcmp(lastcmd, "flatpak --system install -y --noninteractive --or-update flathub org.videolan.VLC "), "fixed command line (system, flathub, no shell)");
    CHECK(!strcmp(ask("R org.gimp.GIMP\n", o, sizeof o), "OK\n") && strstr(lastcmd, "uninstall -y --noninteractive org.gimp.GIMP"), "remove catalog app");
    int before = nruns;
    CHECK(!strcmp(ask("I org.evil.Malware\n", o, sizeof o), "ERR 4\n"), "well-formed id NOT in catalog refused");
    CHECK(!strcmp(ask("I org.videolan.VLC --user\n", o, sizeof o), "ERR 3\n"), "option smuggling refused");
    CHECK(!strcmp(ask("I org.videolan.VLC;reboot\n", o, sizeof o), "ERR 3\n"), "shell metacharacters refused");
    CHECK(!strcmp(ask("I ../../etc/passwd\n", o, sizeof o), "ERR 3\n"), "path traversal refused");
    CHECK(!strcmp(ask("I https://evil.example/app.flatpakref\n", o, sizeof o), "ERR 3\n"), "URL / flatpakref refused");
    CHECK(!strcmp(ask("I -y\n", o, sizeof o), "ERR 3\n") && !strcmp(ask("I a.b\n", o, sizeof o), "ERR 3\n"), "option-like and too-short ids refused");
    CHECK(!strcmp(ask("X org.videolan.VLC\n", o, sizeof o), "ERR 2\n") && !strcmp(ask("\n", o, sizeof o), "ERR 2\n"), "malformed requests refused");
    { char big[500]; memset(big, 0x61, 399); big[0] = 0x49; big[1] = 0x20; big[399] = 0; strcat(big, "\n"); CHECK(!strcmp(ask(big, o, sizeof o), "ERR 1\n"), "oversized request refused"); }
    CHECK(nruns == before, "flatpak was never run for any refused request");
    CHECK(!strcmp(ask("I fail.app.X\n", o, sizeof o), "ERR 5\n"), "failed install reported as ERR 5");
    mkdir(inst, 0755); char p[300]; snprintf(p, sizeof p, "%s/org.videolan.VLC", inst); mkdir(p, 0755); snprintf(p, sizeof p, "%s/not a valid id", inst); mkdir(p, 0755);
    ask("L\n", o, sizeof o); CHECK(strstr(o, "org.videolan.VLC\n") && !strstr(o, "not a valid") && strstr(o, "OK\n"), "list shows installed valid ids only");
    { char cmd[300]; snprintf(cmd, sizeof cmd, "rm -rf %s", base); (void)!system(cmd); }
    printf("pkg test: %d failure(s)\n", fails); return fails != 0;
}
