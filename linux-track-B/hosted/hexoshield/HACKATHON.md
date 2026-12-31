# HexoShield: hackathon submission copy
Standalone snapshot of SaarOS's built-in antivirus front-end (Rust, std only, no external crates).
- Engine + quarantine (headless, runs anywhere): `cargo test --offline --no-default-features` -> 3 tests, all pass.
- Desktop window (`desktop` feature) links against the SaarOS host's C drawing API; see `INTEGRATION.md`.
- `prototype_app/` = the earlier standalone prototype.
Scans are done by the installed ClamAV; quarantine only touches the user's own regular files, rolls back on any failure and never overwrites on restore.
