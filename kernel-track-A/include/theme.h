#pragma once
/* SaarOS design tokens: ONE place for the colours/metrics shared by the compositor (gui.c, panels.c) and user apps (user/ui.h).
 * Three colour categories (see SAAROS_DESKTOP_ROADMAP.md):
 *   brand    - runtime, follows the wallpaper (th_acc / th_acc2 / th_on in gui.c, HW_ACCENT for apps)
 *   semantic - fixed meaning: success / warning / error / info
 *   neutral  - fixed surfaces, borders, text */
#ifndef RGB
#define RGB(r, g, b) (((unsigned)(r) << 16) | ((unsigned)(g) << 8) | (unsigned)(b))
#endif
/* neutrals: DYNAMIC since the theme engine (src/theme_engine.c): dark surfaces tinted by the wallpaper hue, text contrast enforced (WCAG AA).
 * Kernel/hosted code reads th_pal directly; first-party apps (SAAR_USER_THEME, set by user/ui.h) read the same tokens through HW_ACCENT. */
#ifdef SAAR_USER_THEME
#define T_TOK(i, f) ui_tok(i)
#define T_IS_LIGHT (ui_tok(15) != 0)
#else
#include "theme_engine.h"
#define T_TOK(i, f) (th_pal.f)
#define T_IS_LIGHT (theme_light() != 0)
#endif
#define T_SURFACE  (T_TOK(5, surf))        /* window body       (default #15161C) */
#define T_SURFACE2 (T_TOK(6, surf2))       /* cards, title bars (default #1E1F27) */
#define T_TILE     (T_TOK(7, tile))        /* buttons, tracks   (default #2A2B35) */
#define T_TILE_HOV (T_TOK(8, tile_hov))    /*                   (default #3B3C4A) */
#define T_BORDER   (T_TOK(9, border))      /*                   (default #2E2F3A) */
#define T_PAPER    (T_TOK(10, paper))      /*                   (default #0E0F14) */
#define T_TEXT     (T_TOK(11, text))       /*                   (default #F0F0F5) */
#define T_MUTED    (T_TOK(12, muted))      /*                   (default #989AAB) */
#define T_FAINT    (T_TOK(13, faint))      /* AA on T_SURFACE2  (default #8588A0) */
/* semantic (fixed meaning: never follows the wallpaper) */
/* same meaning in both appearances; the Light values are the deeper tones that keep >= 4.5:1 on white cards */
#define T_SUCCESS  (T_IS_LIGHT ? RGB(0x08, 0x6A, 0x58) : RGB(0x5E, 0xEA, 0xD4))
#define T_WARNING  (T_IS_LIGHT ? RGB(0x95, 0x57, 0x00) : RGB(0xFF, 0xC8, 0x6B))
#define T_ERROR    (T_IS_LIGHT ? RGB(0xBE, 0x23, 0x40) : RGB(0xFF, 0x5D, 0x73))
#define T_INFO     (T_IS_LIGHT ? RGB(0x1D, 0x5C, 0xC0) : RGB(0x7B, 0xB4, 0xFF))
/* POLICY: tokens above are for SaarOS shell + native apps only. Third-party apps (Brave, LibreOffice, store apps) keep their own UI and icons; they may
 * opt in by reading SAAROS_ACCENT_COLOR / SAAROS_ACCENT_ON / SAAROS_COLOR_SCHEME from their environment (theme_env()). Never recolour their icons. */
/* metrics (px) */
#define T_R_WIN   12    /* window corner radius */
#define T_R_CARD  12
#define T_R_CTRL  9     /* buttons, fields */
#define T_PAD     12
