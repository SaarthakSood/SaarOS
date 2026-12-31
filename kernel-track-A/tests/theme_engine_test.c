/* Host test for the OKLCH theme engine: colour maths vs reference values, harmony angles, WCAG contrast for every hue x mode,
 * dominant-colour extraction, persistence round-trip and bad-input rejection. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include "theme_engine.h"
#ifndef RGB
#define RGB(r, g, b) (((unsigned)(r) << 16) | ((unsigned)(g) << 8) | (unsigned)(b))
#endif
/* ---- stubs for the kernel services the engine uses ---- */
uint32_t th_acc, th_acc2, th_on;
static char cfg[64]; static int cfg_n = -1, applies;
uint32_t ata_sectors(void) { return 1000; }
bool fs_ready(void) { return true; }
int fs_write(const char *n, const void *b, uint32_t len) { if (strcmp(n, "theme.cfg")) return -1; memcpy(cfg, b, len); cfg_n = (int)len; return 0; }
int fs_read(const char *n, void *b, uint32_t max) { if (strcmp(n, "theme.cfg") || cfg_n < 0) return -1; int k = cfg_n < (int)max ? cfg_n : (int)max; memcpy(b, cfg, k); return k; }
void gui_theme_apply(void) { applies++; }
int ksnprintf(char *b, size_t n, const char *f, ...) { va_list a; va_start(a, f); int r = vsnprintf(b, n, f, a); va_end(a); return r; }
static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
static int hdiff(int a10, int b10) { int d = ((a10 - b10) % 3600 + 3600) % 3600; return d > 1800 ? 3600 - d : d; }
static void ref(uint32_t rgb, int L, int C, int h10, const char *nm) {                      /* reference values from the OKLab paper / CSS Color 4 */
    int l, c, h; theme_rgb_to_lch(rgb, &l, &c, &h);
    CHECK(abs(l - L) <= 4 && abs(c - C) <= 4 && (C < 20 || hdiff(h, h10) <= 12), "%s: got L%d C%d h%d want L%d C%d h%d", nm, l, c, h, L, C, h10);
}
int main(void) {
    ref(RGB(255, 0, 0), 628, 258, 292, "red"); ref(RGB(0, 255, 0), 866, 295, 1425, "green"); ref(RGB(0, 0, 255), 452, 313, 2641, "blue");
    ref(RGB(255, 255, 255), 1000, 0, 0, "white"); ref(RGB(0, 0, 0), 0, 0, 0, "black"); ref(RGB(0x80, 0x80, 0x80), 600, 0, 0, "grey");
    for (uint32_t c = 0; c < 0x1000000; c += 0x0B1F37) {                                    /* round trip rgb -> lch -> rgb (in-gamut by construction) */
        int l, ch, h; theme_rgb_to_lch(c, &l, &ch, &h); uint32_t b = theme_lch_to_rgb(l, ch, h);
        int dr = abs((int)((c >> 16) & 255) - (int)((b >> 16) & 255)), dg = abs((int)((c >> 8) & 255) - (int)((b >> 8) & 255)), db = abs((int)(c & 255) - (int)(b & 255));
        CHECK(dr <= 4 && dg <= 4 && db <= 4, "roundtrip %06x -> %06x", c, b);
    }
    CHECK(theme_contrast_x100(0xFFFFFF, 0x000000) >= 2098, "contrast white/black = %d", theme_contrast_x100(0xFFFFFF, 0));
    /* palette: every hue (step 5 deg) x every mode */
    int worst_text = 9999, worst_muted = 9999, worst_faint = 9999, worst_on = 9999;
    for (int mode = 0; mode < TH_MODES; mode++) {
        theme_set_mode(mode);
        for (int deg = 0; deg < 360; deg += 5) {
            theme_set_hue(deg);
            int l, c, h; theme_rgb_to_lch(th_pal.acc, &l, &c, &h);
            int want1 = mode == TH_COMPLEMENTARY ? 1800 : mode == TH_ANALOGOUS ? 300 : 1200, want2 = mode == TH_COMPLEMENTARY ? 1800 : mode == TH_ANALOGOUS ? -300 : 2400;
            int l1, c1, h1, l2, c2, h2; theme_rgb_to_lch(th_pal.comp, &l1, &c1, &h1); theme_rgb_to_lch(th_pal.comp2, &l2, &c2, &h2);
            CHECK(hdiff(h, deg * 10) <= 25, "mode %d hue %d: accent hue %d", mode, deg, h / 10);               /* 8-bit quantisation of a chroma-limited colour: a few degrees */
            CHECK(hdiff(h1, h + want1) <= 40, "mode %d hue %d: comp offset got %d want %d", mode, deg, (h1 - h + 3600) % 3600, (want1 + 3600) % 3600);
            CHECK(hdiff(h2, h + want2) <= 40, "mode %d hue %d: comp2 offset", mode, deg);
            int ct = theme_contrast_x100(th_pal.text, th_pal.surf), cm = theme_contrast_x100(th_pal.muted, th_pal.tile), cf = theme_contrast_x100(th_pal.faint, th_pal.surf2), co = theme_contrast_x100(th_pal.on, th_pal.acc);
            if (ct < worst_text) worst_text = ct; if (cm < worst_muted) worst_muted = cm; if (cf < worst_faint) worst_faint = cf; if (co < worst_on) worst_on = co;
            CHECK(ct >= 450 && cm >= 450 && cf >= 450 && co >= 450, "mode %d hue %d: contrast text %d muted %d faint %d on-accent %d", mode, deg, ct, cm, cf, co);
            CHECK(theme_contrast_x100(th_pal.acc, th_pal.surf) >= 450, "accent on surface %d", theme_contrast_x100(th_pal.acc, th_pal.surf));
            int sl; theme_rgb_to_lch(th_pal.surf, &sl, 0, 0); CHECK(sl < 300, "surface not dark: L%d", sl);   /* always a dark background */
            CHECK(th_acc == th_pal.acc && th_on == th_pal.on && th_acc2 == th_pal.acc2, "legacy globals out of sync");
        }
    }
    /* colour-blind safe mode: complementary/triadic partners sit on the blue<->amber axis (never red<->green), every on-colour still >= 4.5:1 */
    CHECK(theme_set_cb(2) == -1 && theme_set_cb(-1) == -1 && theme_set_cb(1) == 1 && theme_cb() == 1, "cb toggle");
    int worst_cb_on = 9999;
    for (int mode = 0; mode < TH_MODES; mode++) {
        theme_set_mode(mode);
        for (int deg = 0; deg < 360; deg += 5) {
            theme_set_hue(deg);
            int h0, h1, h2; theme_rgb_to_lch(th_pal.acc, 0, 0, &h0); theme_rgb_to_lch(th_pal.comp, 0, 0, &h1); theme_rgb_to_lch(th_pal.comp2, 0, 0, &h2);
            if (mode != TH_ANALOGOUS) CHECK((hdiff(h1, 2640) <= 100 || hdiff(h1, 800) <= 100) && (hdiff(h2, 2640) <= 100 || hdiff(h2, 800) <= 100), "cb mode %d hue %d: partners %d %d not on blue/amber", mode, deg, h1 / 10, h2 / 10);
            if (mode != TH_ANALOGOUS) CHECK(hdiff(h0, h1) >= 700, "cb mode %d hue %d: partner too close to accent (%d)", mode, deg, hdiff(h0, h1));
            int c1 = theme_contrast_x100(theme_on(th_pal.comp), th_pal.comp), c2 = theme_contrast_x100(theme_on(th_pal.comp2), th_pal.comp2), c0 = theme_contrast_x100(th_pal.on, th_pal.acc);
            worst_cb_on = c0 < worst_cb_on ? c0 : worst_cb_on; worst_cb_on = c1 < worst_cb_on ? c1 : worst_cb_on; worst_cb_on = c2 < worst_cb_on ? c2 : worst_cb_on;
            CHECK(c0 >= 450 && c1 >= 450 && c2 >= 450, "cb mode %d hue %d: on-colour contrast %d %d %d", mode, deg, c0, c1, c2);
            CHECK(theme_hw(14u << 16) == (int)(theme_on(th_pal.comp) & 0xFFFFFF) && theme_hw(12u << 16) == 1, "HW ops 12/14");
        }
    }
    CHECK(cfg_n > 0 && !strncmp(cfg, "SAART1 2 355 1", 14), "cb cfg = '%.*s'", cfg_n, cfg);
    theme_set_cb(0); strcpy(cfg, "SAART1 0 -1 1\n"); cfg_n = 14; theme_load(); CHECK(theme_cb() == 1 && theme_manual_hue() == -1, "cb reload");
    strcpy(cfg, "SAART1 0 -1\n"); cfg_n = 12; theme_load(); CHECK(theme_cb() == 0, "old 2-field cfg loads with cb off");
    theme_set_cb(0);
    /* WCAG clamp: any fg/bg pair ends >= 4.5:1; a passing fg is returned untouched; hue is kept */
    for (uint32_t a = 0x010203; a < 0x1000000; a += 0x07A3B5) for (uint32_t b = 0x000000; b < 0x1000000; b += 0x1F7C93) {
        uint32_t o = theme_clamp(a, b, 450); CHECK(theme_contrast_x100(o, b) >= 450, "clamp %06x on %06x -> %06x (%d)", a, b, o, theme_contrast_x100(o, b));
        if (theme_contrast_x100(a, b) >= 450) CHECK(o == a, "clamp changed a passing colour");
    }
    { const char *ev[4]; theme_set_hue(200); int n = theme_env(ev, 4); char want[40]; snprintf(want, sizeof want, "SAAROS_ACCENT_COLOR=#%06x", th_pal.acc & 0xFFFFFF);
      CHECK(n == 3 && !strcmp(ev[0], want) && !strncmp(ev[1], "SAAROS_ACCENT_ON=#", 18) && !strcmp(ev[2], "SAAROS_COLOR_SCHEME=dark") && theme_env(ev, 2) == 0, "env tokens: %s", ev[0]); }
    /* exact harmony angles on a fixed, in-gamut accent (hue 250, no quantisation noise at this chroma) */
    theme_set_hue(250);
    theme_set_mode(TH_COMPLEMENTARY); { int h0, h1; theme_rgb_to_lch(th_pal.acc, 0, 0, &h0); theme_rgb_to_lch(th_pal.comp, 0, 0, &h1); CHECK(abs(hdiff(h1, h0) - 1800) <= 25, "complementary = %d.%d deg", hdiff(h1, h0) / 10, hdiff(h1, h0) % 10); }
    theme_set_mode(TH_ANALOGOUS);     { int h0, h1; theme_rgb_to_lch(th_pal.acc, 0, 0, &h0); theme_rgb_to_lch(th_pal.comp, 0, 0, &h1); CHECK(abs(hdiff(h1, h0) - 300) <= 25, "analogous = %d", hdiff(h1, h0)); }
    theme_set_mode(TH_TRIADIC);       { int h0, h1, h2; theme_rgb_to_lch(th_pal.acc, 0, 0, &h0); theme_rgb_to_lch(th_pal.comp, 0, 0, &h1); theme_rgb_to_lch(th_pal.comp2, 0, 0, &h2); CHECK(abs(hdiff(h1, h0) - 1200) <= 25 && abs(hdiff(h2, h0) - 1200) <= 25 && hdiff(h1, h2) >= 1100, "triadic %d %d", hdiff(h1, h0), hdiff(h2, h0)); }
    /* extraction: 70 % blue / 25 % amber / 5 % grey must give blue primary, amber secondary; plain grey must be 'no colour' */
    enum { W = 200, H = 100 }; static uint32_t px[W * H];
    for (int i = 0; i < W * H; i++) px[i] = i % 100 < 70 ? RGB(40, 90, 230) : i % 100 < 95 ? RGB(235, 160, 30) : RGB(40, 40, 44);
    theme_analyze(px, W, H);
    int hb, ha; theme_rgb_to_lch(RGB(40, 90, 230), 0, 0, &hb); theme_rgb_to_lch(RGB(235, 160, 30), 0, 0, &ha);
    CHECK(th_src.valid && hdiff(th_src.hue, hb) <= 40, "primary hue %d want %d", th_src.hue, hb);
    CHECK(th_src.valid2 && hdiff(th_src.hue2, ha) <= 40, "secondary hue %d want %d", th_src.hue2, ha);
    for (int i = 0; i < W * H; i++) px[i] = RGB(110, 110, 112);
    theme_analyze(px, W, H); CHECK(!th_src.valid, "grey wallpaper must not produce a hue");
    theme_set_hue(-1); theme_set_mode(TH_COMPLEMENTARY); CHECK(th_pal.acc != 0, "neutral wallpaper falls back to the default accent"); { int hh; theme_rgb_to_lch(th_pal.acc, 0, 0, &hh); int dh; theme_rgb_to_lch(RGB(0x8B, 0x9C, 0xFF), 0, 0, &dh); CHECK(hdiff(hh, dh) <= 30, "default hue %d", hh); }
    for (int i = 0; i < W * H; i++) px[i] = RGB(220, 40, 60);                                   /* a hot red wallpaper -> auto mode follows it */
    theme_analyze(px, W, H); theme_rebuild(); { int hh, hr; theme_rgb_to_lch(th_pal.acc, 0, 0, &hh); theme_rgb_to_lch(RGB(220, 40, 60), 0, 0, &hr); CHECK(hdiff(hh, hr) <= 40, "auto accent hue %d want %d", hh, hr); }
    /* persistence + bad input */
    CHECK(theme_set_mode(9) == -1 && theme_set_mode(-1) == -1 && theme_set_hue(360) == -1 && theme_set_hue(-2) == -1, "bad values must be rejected");
    theme_set_mode(TH_TRIADIC); theme_set_hue(200); CHECK(cfg_n > 0 && !strncmp(cfg, "SAART1 2 200", 12), "cfg = '%.*s'", cfg_n, cfg);
    theme_set_mode(TH_COMPLEMENTARY); theme_set_hue(-1); CHECK(theme_mode() == 0 && theme_manual_hue() == -1, "reset");
    strcpy(cfg, "SAART1 2 200\n"); cfg_n = 13; theme_load(); CHECK(theme_mode() == TH_TRIADIC && theme_manual_hue() == 200, "reload mode %d hue %d", theme_mode(), theme_manual_hue());
    strcpy(cfg, "SAART1 2 -1\n"); cfg_n = 12; theme_load(); CHECK(theme_mode() == TH_TRIADIC && theme_manual_hue() == -1, "reload auto");
    strcpy(cfg, "garbage\n"); cfg_n = 8; theme_load(); CHECK(theme_mode() == TH_TRIADIC, "garbage cfg must keep the old settings");
    strcpy(cfg, "SAART1 9 20\n"); cfg_n = 12; theme_load(); CHECK(theme_mode() == TH_TRIADIC, "out-of-range mode ignored");
    strcpy(cfg, "SAART1 1 999\n"); cfg_n = 13; theme_load(); CHECK(theme_mode() == TH_TRIADIC, "out-of-range hue ignored");
    CHECK(theme_token(TK_GEN) > 0 && theme_token(TK_ACC) == th_pal.acc && theme_token(99) == 0, "token API");
    CHECK(theme_hw((3u << 16) | 120) == 120 && theme_hw(2u << 16) == 120 && theme_hw((3u << 16) | 0xFFFF) == -1 && theme_hw((1u << 16) | 1) == 1 && theme_hw(0) == 1 && theme_hw(99u << 16) == -1, "HW_THEME ops");
    /* Light appearance: every hue x mode x colour-blind setting keeps AA contrast on the light surfaces; semantic colours too */
    {
        int w_text = 9999, w_muted = 9999, w_faint = 9999, w_on = 9999, w_acc = 9999, w_acc2 = 9999, w_sem = 9999;
        static const uint32_t sem[4] = { RGB(0x08, 0x6A, 0x58), RGB(0x95, 0x57, 0x00), RGB(0xBE, 0x23, 0x40), RGB(0x1D, 0x5C, 0xC0) };   /* T_SUCCESS / WARNING / ERROR / INFO in Light (theme.h) */
        CHECK(theme_set_light(3) == -1 && theme_set_light(-1) == -1 && theme_set_light(1) == 1 && theme_light() == 1 && theme_hw(16u << 16) == 1, "light toggle");
        for (int cbv = 0; cbv < 2; cbv++) for (int mode = 0; mode < TH_MODES; mode++) {
            theme_set_cb(cbv); theme_set_mode(mode);
            for (int deg = 0; deg < 360; deg += 5) {
                theme_set_hue(deg);
                int sl, tl; theme_rgb_to_lch(th_pal.surf, &sl, 0, 0); theme_rgb_to_lch(th_pal.text, &tl, 0, 0);
                CHECK(sl > 800 && tl < 400, "light: surface L%d text L%d", sl, tl);
                int ct = theme_contrast_x100(th_pal.text, th_pal.surf), ct2 = theme_contrast_x100(th_pal.text, th_pal.tile), cm = theme_contrast_x100(th_pal.muted, th_pal.tile), cf = theme_contrast_x100(th_pal.faint, th_pal.surf2);
                int co = theme_contrast_x100(th_pal.on, th_pal.acc), ca = theme_contrast_x100(th_pal.acc, th_pal.surf2), ca2 = theme_contrast_x100(th_pal.acc2, th_pal.surf2);
                if (ct < w_text) w_text = ct; if (cm < w_muted) w_muted = cm; if (cf < w_faint) w_faint = cf; if (co < w_on) w_on = co; if (ca < w_acc) w_acc = ca; if (ca2 < w_acc2) w_acc2 = ca2;
                CHECK(ct >= 450 && ct2 >= 450 && cm >= 450 && cf >= 450 && co >= 450 && ca >= 450 && ca2 >= 450, "light cb%d mode %d hue %d: text %d/%d muted %d faint %d on %d acc %d acc2 %d", cbv, mode, deg, ct, ct2, cm, cf, co, ca, ca2);
                CHECK(theme_contrast_x100(theme_on(th_pal.comp), th_pal.comp) >= 450 && theme_contrast_x100(theme_on(th_pal.comp2), th_pal.comp2) >= 450, "light: on-partner contrast");
                CHECK(th_acc == th_pal.acc && th_on == th_pal.on && th_acc2 == th_pal.acc2, "light: legacy globals out of sync");
                CHECK(theme_token(TK_LIGHT) == 1 && theme_hw(17u << 16 | 1) == 1, "light token / op 17");
            }
        }
        theme_set_cb(0);
        for (int i = 0; i < 4; i++) { int c1 = theme_contrast_x100(sem[i], th_pal.surf2), c2 = theme_contrast_x100(sem[i], th_pal.tile); if (c1 < w_sem) w_sem = c1; if (c2 < w_sem) w_sem = c2; CHECK(c1 >= 450 && c2 >= 450, "light semantic %d: %d / %d", i, c1, c2); }
        /* persistence: 4th field, old files still load as Dark, toggling back drops the field */
        theme_set_mode(TH_ANALOGOUS); theme_set_hue(200); theme_set_light(1);
        CHECK(cfg_n > 0 && !strncmp(cfg, "SAART1 1 200 0 1", 16), "light cfg = '%.*s'", cfg_n, cfg);
        theme_set_light(0); theme_set_light(0); strcpy(cfg, "SAART1 1 200 0 1\n"); cfg_n = 17; theme_load(); CHECK(theme_light() == 1 && theme_mode() == TH_ANALOGOUS && theme_manual_hue() == 200 && !theme_cb(), "light reload");
        strcpy(cfg, "SAART1 1 200 1 1\n"); cfg_n = 17; theme_load(); CHECK(theme_light() == 1 && theme_cb() == 1, "light + cb reload");
        strcpy(cfg, "SAART1 1 200 1\n"); cfg_n = 15; theme_load(); CHECK(theme_light() == 0 && theme_cb() == 1, "old cb-only cfg loads Dark");
        strcpy(cfg, "SAART1 1 200\n"); cfg_n = 13; theme_load(); CHECK(theme_light() == 0 && !theme_cb(), "old 2-field cfg loads Dark");
        { const char *ev[4]; theme_set_light(1); int n = theme_env(ev, 4); CHECK(n == 3 && !strcmp(ev[2], "SAAROS_COLOR_SCHEME=light"), "env scheme light"); }
        theme_set_light(0); CHECK(cfg_n > 0 && !strncmp(cfg, "SAART1 1 200", 12) && cfg_n == 13, "dark again drops the 4th field: '%.*s'", cfg_n, cfg);
        printf("light worst contrast x100: text/surf %d, muted/tile %d, faint/surf2 %d, on-accent %d, accent/surf2 %d, accent2/surf2 %d, semantic %d\n", w_text, w_muted, w_faint, w_on, w_acc, w_acc2, w_sem);
    }
    printf("worst contrast x100: text/surf %d, muted/tile %d, faint/raised %d, on-accent %d, cb on-colours %d\n", worst_text, worst_muted, worst_faint, worst_on, worst_cb_on);
    printf("theme_engine: %d/%d checks passed\n", checks - fails, checks);
    return fails ? 1 : 0;
}
