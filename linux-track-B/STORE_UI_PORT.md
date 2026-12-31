# Store UI port (Base44 SaarOS Store -> native store_ui.c)

Source: two Chrome MHT exports of the Base44 preview (Discover `/`, Browse `/browse`). Only those two routes were captured; the detail page was restyled to match, not copied.

Tokens (hsl in the web CSS -> rgb in store_ui.c): background 222 28% 5%, card 222 22% 8%, border 220 14% 17%, foreground 210 24% 96%, muted 215 14% 63%, primary (amber) 30 58% 58%. Accent is fixed amber (not wallpaper-driven) to match the web design.

Layout ported: top bar (logo tile, SaarOS Store, Discover/Browse/Installed/Updates pills, search pill, avatar) / Discover: badge, hero, stats, featured card with rings, category chips, "Chosen by the maintainers" 6-card grid, "New in the catalogue" list / Browse: eyebrow, title, count, chips, 1-3 column card grid (logo, name, 2-line description, Flatpak or Installed, category) / Installed / Updates / detail page.

Design notes
- Drawing and hit-testing share one hit[] list built while drawing (no duplicated geometry).
- Window opens 900x620 (bounded by screen). Cards use 1/2/3 columns by width.
- Fonts: only the three native faces exist; the web fonts (Bricolage Grotesque, Instrument Sans) are not bundled.
- Test hooks: SAAROS_STORE_VIEW=0..3, SAAROS_STORE_CAT=n, SAAROS_STORE_SCROLL=px, SAAROS_STORE_DETAIL=idx, SAAROS_STORE_QUERY=text.
- Headless frame: `SAAROS_RES=1280x800 SAAROS_HEADLESS=80 SAAROS_LAUNCHER=store SAAROS_LAUNCHER_ENTER=0 SAAROS_STORE_VIEW=1 ./saaros-desktop` -> /tmp/saaros_frame.ppm
- `make WAYLAND=off store-ui-test`: 30 checks pass (ASan/UBSan).

## v0.10.1 additions
Tab focus ring + Enter/Space, Sort (A-Z/Size), "More in <category>" on detail, installed count on the Installed tab. Hooks unchanged.
