#define SAAR_USE_LIBC
#include "lib.h"
/* Ring-3 self check of the libc subset + VFS. Exit code 77 = everything passed, otherwise the number of the first failing check. */
#define CHECK(n, c) do { if (!(c)) return (n); } while (0)

static int body(void) {
    char *a = malloc(100), *b = malloc(5000);
    CHECK(1, a && b && a != b);
    memset(b, 0x5A, 5000); strcpy(a, "saar");
    free(b);
    char *c = calloc(64, 1);
    CHECK(2, c && c[0] == 0 && c[63] == 0 && !strcmp(a, "saar"));
    c = realloc(c, 2000); CHECK(3, c != NULL);
    free(c); free(a);

    char buf[64];
    CHECK(4, snprintf(buf, sizeof buf, "%d-%s-%x", 12, "ok", 255) == 8 && !strcmp(buf, "12-ok-ff"));

    FILE *f = fopen("ram/t.txt", "w"); CHECK(5, f);
    for (int i = 0; i < 100; i++) { snprintf(buf, sizeof buf, "row %d\n", i); fputs(buf, f); }
    CHECK(6, fclose(f) == 0);
    f = fopen("ram/t.txt", "r"); CHECK(7, f);
    CHECK(8, fgets(buf, sizeof buf, f) && !strcmp(buf, "row 0\n"));
    CHECK(9, fseek(f, -7, SEEK_END) == 0 && fgets(buf, sizeof buf, f) && !strcmp(buf, "row 99\n"));
    fclose(f);
    CHECK(10, fopen("ram/missing", "r") == NULL);

    char name[32]; int found = 0;
    for (int i = 0; readdir_idx(i, name) >= 0; i++) if (!strcmp(name, "ram/t.txt")) found = 1;
    CHECK(11, found);
    CHECK(12, lc_write(1, "[libctest] stdout works\n", 24) == 24);
    CHECK(13, lc_sbrk(0x10000000) == (void *)-1);                 /* heap limit is enforced */
    CHECK(14, hw_control(HW_MEM_TOTAL_KIB, 0) > 0 && hw_control(999, 0) == -1);

    char *tok, *sv, line[] = "ls -la /";
    int n = 0;
    for (tok = strtok_r(line, " ", &sv); tok; tok = strtok_r(NULL, " ", &sv)) n++;
    CHECK(15, n == 3);
    CHECK(16, malloc((size_t)-1) == NULL && malloc((size_t)1 << 32) == NULL);   /* oversize must fail, not wrap */
    return 77;
}
int main(void) { return body(); }
