//! HexoShield for SaarOS, written entirely in Rust (no external crates).
//!  * engine: drives ClamAV (clamscan), log + history           * quar: opt-in quarantine (own files only, restore, delete)
//!  * ui (feature "desktop"): the SaarOS window + C ABI used by the host: hexo_poll, hexo_ui_pump, hexo_ui_open
#[cfg(feature = "desktop")]
mod abi;
pub mod engine;
#[cfg(feature = "desktop")]
mod gfx;
pub mod quar;
pub mod sys;
#[cfg(feature = "desktop")]
pub mod ui;
pub mod update;
