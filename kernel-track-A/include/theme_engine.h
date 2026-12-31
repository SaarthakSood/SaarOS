#pragma once
/* SaarOS dynamic theme engine (OKLCH, integer-only: the kernel is built with -mgeneral-regs-only).
 * Pipeline: wallpaper pixels -> theme_analyze() (dominant hues in OKLCH) -> theme_rebuild() (palette for the chosen harmony mode,
 * dark surfaces tinted by the hue, text contrast enforced) -> th_pal + legacy th_acc/th_acc2/th_on -> every app reads tokens via
 * theme_token() / HW_ACCENT. Units: L and C in 1/1000 (L 0..1000, C 0..400), hue in 1/10 degree (0..3599). */
#include <stdint.h>
enum { TH_COMPLEMENTARY = 0, TH_ANALOGOUS = 1, TH_TRIADIC = 2, TH_MODES = 3 };
enum { TK_ACC, TK_ON, TK_ACC2, TK_COMP, TK_COMP2, TK_SURF, TK_SURF2, TK_TILE, TK_TILE_HOV, TK_BORDER, TK_PAPER, TK_TEXT, TK_MUTED, TK_FAINT, TK_GEN, TK_LIGHT, TK_COUNT };   /* TK_GEN = palette generation, TK_LIGHT = 1 when the Light appearance is on */
typedef struct { uint32_t acc, on, acc2, comp, comp2, surf, surf2, tile, tile_hov, border, paper, text, muted, faint; } theme_pal_t;
typedef struct { int valid; int hue, chroma, light;          /* primary dominant colour (valid = wallpaper had usable colour) */
                 int hue2, chroma2, valid2;                  /* secondary dominant colour (>= 60 degrees away) */
                 int mean_l, samples; } theme_src_t;
extern theme_pal_t th_pal;
extern theme_src_t th_src;
extern volatile uint32_t th_gen;                             /* bumps on every palette change */
void     theme_analyze(const uint32_t *px, int w, int h);   /* wallpaper -> th_src (does not touch the palette) */
void     theme_rebuild(void);                                /* th_src + mode + manual hue -> th_pal; bumps th_gen */
int      theme_mode(void);   int theme_set_mode(int m);      /* TH_*; applies + saves; -1 = bad value */
int      theme_manual_hue(void);  int theme_set_hue(int deg); /* -1 = follow the wallpaper; 0..359 manual override; applies + saves */
uint32_t theme_token(int tk);                                /* 0xRRGGBB, or the generation for TK_GEN */
int      theme_hw(uint32_t arg);                             /* HW_THEME syscall: arg = op << 16 | value */
void     theme_load(void);                                   /* theme.cfg from SaarFS (call after fs is up and before the first wallpaper render) */
/* OKLCH helpers (also used by the tests) */
void     theme_rgb_to_lch(uint32_t rgb, int *L, int *C, int *h10);
uint32_t theme_lch_to_rgb(int L, int C, int h10);            /* chroma is reduced until the colour fits sRGB; hue is kept */
int      theme_contrast_x100(uint32_t a, uint32_t b);        /* WCAG contrast ratio * 100 */
uint32_t theme_clamp(uint32_t fg, uint32_t bg, int min_x100); /* move fg lightness in OKLCH (hue kept) until contrast(fg,bg) >= min; falls back to black/white */
uint32_t theme_on(uint32_t bg);                              /* readable text colour for a dynamic button/tab background: >= 4.5:1 always */
int      theme_glass(void);
int      theme_light(void); int theme_set_light(int on);       /* appearance: 0 = Dark (default), 1 = Light; applies + saves (4th field of theme.cfg) */
int      theme_cb(void);  int theme_set_cb(int on);          /* colour-blind safe mode: partners move from red<->green to the blue<->amber axis; applies + saves */
int      theme_env(const char **out, int max);               /* opt-in read-only tokens for third-party apps: SAAROS_ACCENT_COLOR=#rrggbb, SAAROS_ACCENT_ON, SAAROS_COLOR_SCHEME */
