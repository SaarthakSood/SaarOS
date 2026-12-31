# SaarOS desktop design system
Source of truth in code: `kernel-track-A/include/theme.h` (+ `th_acc`, `th_acc2`, `th_on` derived from the wallpaper at runtime).
Figma mirror: https://www.figma.com/design/qWi0FQ33MX95J0rnyn8cHy (pages: Foundations, Components, App Store screens). Variables there are named after the code tokens (`T_SURFACE` -> `color/surface/base`, ...). The file is a mirror: change `theme.h` first, then update Figma.

## Principles
1. One dark surface family, one accent. Colour carries meaning (accent = action/selection, semantic colours = status); everything else is neutral.
2. The accent follows the wallpaper, so every window feels part of the same desktop; never hard-code a purple.
3. Density: 34 px controls, 68 px list rows, 12 px card radius, 8/12/16/20/24 spacing. Rows and buttons never move when state changes.
4. Every list has an empty state that says what to do next. Every long operation shows a busy state on the control that started it.
5. Text must pass WCAG AA (4.5:1) on the surface it sits on, including "faint" text.

## Tokens (theme.h -> Figma variable)
| Role | Code | Value | Figma |
|---|---|---|---|
| Window body | T_SURFACE | #15161C | color/surface/base |
| Cards, title bars, sidebar | T_SURFACE2 | #1E1F27 | color/surface/raised |
| Buttons, tracks | T_TILE / T_TILE_HOV | #2A2B35 / #3B3C4A | color/surface/tile(-hover) |
| Border | T_BORDER | #2E2F3A | color/border/default |
| Text | T_TEXT / T_MUTED / T_FAINT | #F0F0F5 / #989AAB / **#8588A0** | color/text/* |
| Semantic | T_SUCCESS / WARNING / ERROR / INFO | #5EEAD4 / #FFC86B / #FF5D73 / #7BB4FF | color/semantic/* |
| Brand | th_acc / th_acc2 / th_on | wallpaper-derived (sample #632EE8 / #9D7CF1 / #F4F0FF) | color/brand/* |
| Radius | T_R_CTRL / T_R_CARD / T_R_WIN | 9 / 12 / 12 | radius/* |
Type (faces in the desktop font renderer, Inter-like): Body 14/18, Body bold 14/18, Title 22/28, Display 38/47.

## Contrast audit (computed, WCAG relative luminance)
| Text | on surface | on raised | on tile |
|---|---|---|---|
| T_TEXT | 15.9 | 14.4 | 12.4 |
| T_MUTED | 6.5 | 5.9 | 5.1 |
| T_FAINT (old #6C6E80) | 3.6 | **3.3 FAIL** | **2.8 FAIL** |
| T_FAINT (new #8588A0) | 5.2 | 4.7 | 4.0 (use only on surface/raised or darker) |
| th_acc2 on raised | 5.1 | | |
| on-accent text on accent | 6.1 | | |
Rule: T_FAINT may be used on T_SURFACE / T_SURFACE2 / T_PAPER, not on T_TILE.

## Components (Figma "Components" page, code in `hosted/store_ui.c` for the Store)
- Button: Primary (accent, "Install"), Secondary (tile, "Open"), Busy (outlined, "Installing" + moving progress segment). 96x34, radius 9.
- Sidebar item: Default / Selected (tinted fill + 3 px accent bar, count right-aligned). 164x34.
- App row: 68 px, 44 px monogram tile (stable colour per app name from the semantic palette), name (bold), "Category - description" (muted, ellipsised), action button right.
- Search field: 34 px, magnifier, accent ring when it has text, Esc clears.
- Window chrome: 36 px title bar, window radius 12, accent top edge (existing).

## Screens designed (Figma + implemented)
App Store: Discover (all apps), Installed, category views, No-results empty state. Dock tile = 2x2 apps grid (accent tile pink/magenta). Launcher: `store` lists installable apps; "App Store" opens the window.

## Not done yet
Dark-only (no light theme); no per-app icons (monograms until icons are bundled); no keyboard focus ring on list rows; Settings sidebar icons use mixed saturation (to be unified); launcher results have no icons or categories; Figma has no Settings/Files/Launcher screens yet. See NEXT_STEPS.md.
