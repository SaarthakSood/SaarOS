# HexoShield (Rust)

SaarOS's built-in antivirus front-end, written entirely in Rust with **no external crates** (std only; libc functions are declared by hand in `src/sys.rs`).

| file | what it is |
|---|---|
| `src/engine.rs` | drives the separately installed ClamAV (`clamscan`) as an unprivileged child: argv without a shell, log, history, signature age |
| `src/quar.rs` | opt-in quarantine: own regular files only, copy -> verify -> record -> remove original (any failure rolls back), restore never overwrites, delete is permanent |
| `src/ui.rs` | the SaarOS window ported from the "HexoShield Visual system" PDF: nav rail, Overview, Scan, Protection, Threats, Quarantine, Logs, Settings, splash screen, faint hexagon watermark, folder picker, scheduled scan, confirm dialog |
| `src/gfx.rs` | bindings to the host's C drawing/window API (kernel.h) + safe wrappers |
| `src/abi.rs` | the only symbols the host links against: `hexo_poll`, `hexo_ui_pump`, `hexo_ui_open` |
| `assets/hexo_hero.jpg` | hero hexagon (baseline JPEG 340x371, from the PDF), embedded with `include_bytes!` |
| `tests/engine_quar.rs` | 2 integration tests (about 60 checks): fake scanners for every exit path, real ClamAV when installed, every quarantine safety rule |

Build: `cargo build --release --offline` (rustc >= 1.70, tested with 1.75) -> `target/release/libhexoshield.a`.
Tests: `cargo test --offline --no-default-features` (no desktop needed). The `desktop` feature (default) is only the window; it needs the host's C symbols at link time.

Environment hooks (tests / screenshots only): `SAAROS_HEXO_ENGINE`, `SAAROS_HEXO_DB`, `SAAROS_HEXO_SIGDIR`, `SAAROS_HEXO_HISTORY`, `SAAROS_HEXO_SETTINGS`, `SAAROS_HEXO_EXCL`, `SAAROS_HEXO_QDIR`, `SAAROS_HEXO_DISKS`,
`SAAROS_HEXO_PAGE=0..7` (7 = folder picker), `SAAROS_HEXO_AUTOSCAN=<path>`, `SAAROS_HEXO_SPLASH_MS=<ms>` (0 = no splash), `SAAROS_HEXO_SPLASH_FREEZE=<ms>`, `SAAROS_HEXO_SCHED_TEST=1`.

Tuning: splash length = max(`SPLASH_MIN_MS`, sum of `STEPS` ms) in `ui.rs`. To add a start-up feature add ONE line to `STEPS`. Watermark strength = `WM_PCT`.

Scan exclusions: `engine::excl_*` (Settings page). Signature updates: `update::start()` downloads `main.cvd`, `daily.cvd`, `bytecode.cvd`, and `database-manifest.json` from the `db` release in `SaarthakSood/hexosheild-db` (Protection page > "Update now"). It verifies each file's size and SHA-256, stages the complete set, then atomically swaps it into `~/.hexoshield-db`. The scanner automatically uses that folder. ClamAV's own signed CVD format provides an additional signature check when the engine loads the databases. Not built: real-time protection (needs fanotify + root).
