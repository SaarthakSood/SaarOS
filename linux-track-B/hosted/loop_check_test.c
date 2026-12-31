/* Mock-based unit test of loop_check.c (no root, no disk): gcc -Wall -Wextra -o loop_check_test loop_check_test.c loop_check.c */
#include <stdio.h>
#include <string.h>
#include "loop_check_shim.h"
int saaros_loop_check(void);
enum { OK, MOUNT_FAIL, NO_HELLO, BAD_CONTENT, UNMOUNT_FAIL, NO_DEV };
static int scenario, unmounts; static bool opt_in_seen;
int host_rodisk_count(void) { return 1; }
bool host_rodisk_info(int i, svc_rodisk_t *o) { if (i) return false; memset(o, 0, sizeof *o); strcpy(o->dev, scenario == NO_DEV ? "sda1" : "loop0"); return true; }
int host_rodisk_mount(int i, bool opt_in) { (void)i; opt_in_seen = opt_in; return scenario == MOUNT_FAIL ? -2 : 0; }
int host_rodisk_unmount(int i) { (void)i; unmounts++; return scenario == UNMOUNT_FAIL ? -2 : 0; }
int host_ro_readdir(const char *path, int idx, vfs_dirent_t *o) {
    if (strcmp(path, "ro/loop0/")) return -1;
    memset(o, 0, sizeof *o);
    if (idx == 0 && scenario != NO_HELLO) { strcpy(o->name, "hello.txt"); o->size = 12; return 0; }
    if (idx == (scenario == NO_HELLO ? 0 : 1)) { strcpy(o->name, "dir"); o->flags = 1; return 0; }
    return -1;
}
int host_ro_read(const char *path, uint32_t off, void *buf, uint32_t max) {
    if (strcmp(path, "ro/loop0/hello.txt") || off) return -1;
    const char *c = scenario == BAD_CONTENT ? "hello XXXXXX" : "hello saaros"; uint32_t n = max < 12 ? max : 12; memcpy(buf, c, n); return (int)n;
}
static int bad;
static void run(const char *name, int sc, int want) {
    scenario = sc; unmounts = 0; opt_in_seen = false; int got = saaros_loop_check();
    if (got == want) printf("PASS %s\n", name); else { printf("FAIL %s (want %d got %d)\n", name, want, got); bad++; }
}
int main(void) {
    run("normal", OK, 0); if (!opt_in_seen || unmounts != 1) { puts("FAIL opt-in / unmount count"); bad++; } else puts("PASS opt-in + one unmount");
    run("mount failure", MOUNT_FAIL, 3); if (unmounts) { puts("FAIL unmount after failed mount"); bad++; } else puts("PASS no unmount after failed mount");
    run("hello.txt missing", NO_HELLO, 5);
    run("content mismatch", BAD_CONTENT, 8);
    run("unmount failure", UNMOUNT_FAIL, 9);
    run("device not listed", NO_DEV, 2);
    printf("loop_check unit test: %d failure(s)\n", bad); return bad ? 1 : 0;
}
