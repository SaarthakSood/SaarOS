/* Smoke test for libsaaros_rust.a (calculator + file manager). Drafted by the OpenRouter free model via the Sarthak33353 MCP connector, reviewed and kept as is. */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include "saar_calc.h"
#include "saar_fm.h"
static int total = 0, passed = 0;
static FmHandle *fm;
static void report(const char *name, int ok, const char *exp, const char *got) {
    total++;
    if (ok) { passed++; printf("PASS %s\n", name); }
    else printf("FAIL %s expected %s got %s\n", name, exp, got ? got : "NULL");
}
static void check_owned(const char *name, char *s) {
    report(name, s != NULL, "non-NULL", s ? "non-NULL" : "NULL");
    if (s) saar_fm_free_string(s);
}
static void check_rc(const char *name, int32_t rc, int want_negative) {
    char got[32];
    snprintf(got, sizeof got, "%ld", (long)rc);
    report(name, want_negative ? rc < 0 : rc >= 0, want_negative ? "negative" : ">=0", got);
}
static void check_calc(CalcHandle *c, const char *name, const char *expr, const char *exp) {
    char out[128];
    int32_t rc;
    memset(out, 0, sizeof out);
    rc = saar_calc_eval(c, expr, out, sizeof out);
    out[sizeof out - 1] = '\0';
    report(name, rc == 0 && strcmp(out, exp) == 0, exp, out[0] ? out : "<empty>");
}
static void check_calc_err(CalcHandle *c, const char *name, const char *expr) {
    char out[128];
    int32_t rc;
    memset(out, 0, sizeof out);
    rc = saar_calc_eval(c, expr, out, sizeof out);
    check_rc(name, rc, 1);
}
static void check_read(const char *name, const char *path, const char *exp) {
    uint8_t buf[128];
    size_t len = 0, elen = strlen(exp);
    int32_t rc;
    int ok;
    memset(buf, 0, sizeof buf);
    rc = saar_fm_read(fm, path, buf, sizeof buf, &len);
    ok = rc >= 0 && len == elen && memcmp(buf, exp, elen) == 0;
    buf[sizeof buf - 1] = '\0';
    report(name, ok, exp, (const char *)buf);
}
int main(void) {
    CalcHandle *calc = saar_calc_new();
    char out[128]; char got[64]; char *s;
    double v = 0.0, diff; int32_t rc; int64_t id;
    uint8_t mbuf[16]; size_t mlen = 0;
    fm = saar_fm_new_mem();
    report("calc_new", calc != NULL, "non-NULL", calc ? "non-NULL" : "NULL");
    report("fm_new_mem", fm != NULL, "non-NULL", fm ? "non-NULL" : "NULL");
    if (calc && fm) {
        saar_calc_set_angle(calc, 0);
        check_calc(calc, "calc_precedence", "2+3*4", "14");
        check_calc(calc, "calc_pow", "2^10", "1024");
        check_calc(calc, "calc_sqrt", "sqrt(144)", "12");
        check_calc(calc, "calc_factorial", "5!", "120");
        check_calc(calc, "calc_ncr", "ncr(5,2)", "10");
        check_calc(calc, "calc_hex_bitwise", "0xFF & 0b1010", "10");
        memset(out, 0, sizeof out);
        rc = saar_calc_eval(calc, "x=5", out, sizeof out);
        snprintf(got, sizeof got, "%ld", (long)rc);
        report("calc_var_assign", rc == 0, "0", got);
        check_calc(calc, "calc_var_use", "x*2", "10");
        check_calc_err(calc, "calc_div_zero", "1/0");
        check_calc_err(calc, "calc_syntax_error", "2+");
        check_calc_err(calc, "calc_empty_expr", "");
        rc = saar_calc_eval_f64(calc, "sin(30)", &v);
        diff = v - 0.5; if (diff < 0) diff = -diff;
        snprintf(got, sizeof got, "%.12g rc=%ld", v, (long)rc);
        report("calc_sin_deg", rc == 0 && diff < 1e-9, "0.5", got);
        check_owned("fm_mkdir_docs", saar_fm_mkdir(fm, "/docs", 1));
        rc = saar_fm_write(fm, "/docs/a.txt", (const uint8_t *)"hello", 5);
        check_rc("fm_write", rc, 0);
        check_read("fm_read_hello", "/docs/a.txt", "hello");
        s = saar_fm_list(fm, "/docs", 0, 0, 0, NULL);
        report("fm_list_contains", s != NULL && strstr(s, "a.txt") != NULL, "JSON containing a.txt", s ? s : "NULL");
        if (s) saar_fm_free_string(s);
        check_owned("fm_mkdir_docs2", saar_fm_mkdir(fm, "/docs2", 1));
        check_owned("fm_copy", saar_fm_copy(fm, "/docs/a.txt", "/docs2"));
        check_read("fm_copy_read", "/docs2/a.txt", "hello");
        check_owned("fm_rename", saar_fm_rename(fm, "/docs/a.txt", "b.txt"));
        check_owned("fm_move", saar_fm_move(fm, "/docs2/a.txt", "/docs"));
        check_owned("fm_create_file", saar_fm_create_file(fm, "/docs/del.txt"));
        rc = saar_fm_delete(fm, "/docs/del.txt"); check_rc("fm_delete", rc, 0);
        id = saar_fm_trash(fm, "/docs/b.txt");
        snprintf(got, sizeof got, "%lld", (long long)id);
        report("fm_trash", id > 0, "id>0", got);
        if (id > 0) check_owned("fm_restore", saar_fm_restore(fm, (uint64_t)id));
        else report("fm_restore", 0, "non-NULL", "trash failed");
        check_owned("fm_cwd", saar_fm_cwd(fm));
        rc = saar_fm_chdir(fm, "/"); check_rc("fm_chdir_root", rc, 0);
        rc = saar_fm_empty_trash(fm); check_rc("fm_empty_trash", rc, 0);
        rc = saar_fm_read(fm, "/docs/no_such_file_xyz.txt", mbuf, sizeof mbuf, &mlen);
        check_rc("fm_missing_read", rc, 1);
        s = saar_fm_list(fm, "/no_such_dir_xyz", 0, 0, 0, NULL);
        report("fm_missing_list", s == NULL, "NULL", s ? s : "NULL");
        if (s) saar_fm_free_string(s);
    }
    if (calc) saar_calc_free(calc);
    if (fm) saar_fm_free(fm);
    printf("rust_backends: %d/%d checks passed\n", passed, total);
    return passed == total ? 0 : 1;
}
