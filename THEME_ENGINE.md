# SaarOS dynamic theme engine (v0.11.0)

Wallpaper change -> `theme_analyze()` (dominant + secondary hue, OKLCH, 24 hue buckets, <=50k samples) -> `theme_rebuild()` (palette for the mode) -> `th_pal` + `th_gen` -> every app.
Code: `kernel-track-A/src/theme_engine.c`, `include/theme_engine.h`, `include/theme_tables.h` (generated integer tables). Integer maths only (kernel is `-mgeneral-regs-only`).

| Piece | Behaviour |
|---|---|
| Modes | Complementary (+180), Analogous (+30 / -30), Triadic (+120 / +240). Set in Settings > Personalization (mode buttons, 12 hue swatches, Auto, live wheel). |
| Overrides | `HW_THEME` ops: mode, manual hue 0..359 (`Auto` = follow wallpaper). Persisted in SaarFS `theme.cfg` (`SAART1 <mode> <hue|-1>`), loaded before the first wallpaper render. Bad or corrupt files are ignored. |
| Dark UI | Surfaces L .155-.365, chroma .014-.017 tinted by the hue. Text/muted/faint/on-accent are raised until WCAG >= 4.5 (checked for every hue x mode in `tests/theme_engine_test.c`). Neutral wallpaper = old periwinkle. |
| Tokens | `HW_ACCENT` 0..13 = acc, on, acc2, comp, comp2, surf, surf2, tile, tile_hov, border, paper, text, muted, faint; 14 = generation. Kernel code reads `th_pal`; user apps use `ui_tok()` (re-validated per 64 lookups, apps repaint ~2x/s). Semantic colours (success/warning/danger) never follow the wallpaper. |
| Apps | Dock, panels, window chrome, Settings, Files, Calculator (own `tcol`), App Store (accent = harmony **partner** colour), HexoShield (accent = primary; warning amber fixed). |
| Brave | Not patched. `saaros-theme-policy` (root helper, 22-byte validated request from `/run/saaros-theme/request`, `.path` unit) writes the supported Chromium policy `BrowserThemeColor` + `BrowserColorScheme=dark` to `/etc/brave/policies/managed/saaros-theme.json`. The desktop writes the request (`theme_request_sync`, max 1/s); chain desktop -> request -> helper -> JSON verified headless (`#6ec26e`). |

Test hooks (headless): `SAAROS_THEME_MODE`, `SAAROS_THEME_HUE`, `SAAROS_OPEN=store|hexo`, `SAAROS_KEYS` (`~` = Tab), plus the old `SAAROS_WALLPAPER`, `SAAROS_LAUNCH(_ARG)`.

## Verified
- `make test-host`: 30/30 (incl. theme: 1562 checks). Independent float OKLCH cross-check: harmony angle error <= 0.7 deg over 108 palettes (`docs/theme/colour_wheel_check.png`).
- Restart on the same disk image: 0 differing pixels vs first run; fresh disk differs.
- `make TESTDISK=1 test` (QEMU boot) OK, hosted tests (store-ui, hexo, pkg, romount, theme-policy 24/24, rust-backends 32/32), `tools/check_release.sh` OK.
- Screenshots: `docs/theme/sheet_wall_x_mode.png` (4 wallpapers x 3 modes), `sheet_apps.png` (Files/Store/Hexo x 3 wallpapers).

## Rust backends (saaros_rust_backends.zip -> `linux-track-B/rust-backends/`)
`saar_calc` is linked into the hosted desktop and reached through syscall `SVC 14` (weak symbols: Track A kernel without it returns -1 and the app says so). Calculator: Tab / `(` / a letter switches to expression mode (`2+3*4^2`, `sqrt(144)+5!`, `0xFF&0b1010`, `ncr(5,2)`), `=`/Enter evaluates. `saar_fm` is vendored and tested (C test drafted by the OpenRouter model through the Sarthak33353 MCP connector, reviewed) but **not wired into the Files UI**.

## NEXT / limits
1. Real boot test of the `.path`/`.service` units on the ISO; Brave live reload is the documented Chromium behaviour, not tested here (no Brave in the sandbox).
2. LibreOffice and other third-party apps keep their own look (no supported theming API used yet).
3. HexoShield hero image and app icons are fixed artwork.
4. Live ISO keeps `SAAROS_HOME=/tmp/saaros-home`: wallpaper + theme only survive a reboot if that disk image is on persistent storage.
5. Wire `saar_fm` into Files (ops table `SaarVfsOps` over SaarFS), expression mode on Track A real kernel (link saar_calc for no_std).
