# Integrating HexoShield (Rust) into a SaarOS tree

Target: `linux-track-B/hosted/` of a SaarOS tree that still has the C HexoShield (v0.9.6 or v0.9.9).

1. **Copy** this `hexoshield/` folder to `linux-track-B/hosted/hexoshield/` (keep `Cargo.toml`, `Cargo.lock`, `src/`, `assets/`, `tests/`).
2. **Delete the old C files** from `linux-track-B/hosted/`: `hexo_engine.c hexo_ui.c hexo_art.c hexo_quar.c hexo.h hexo_test.c hexo_q_test.c` (whichever exist).
3. **Makefile** (`linux-track-B/hosted/Makefile`):
   - remove `build/hexo_engine.o build/hexo_quar.o build/hexo_art.o build/hexo_ui.o` from `OBJ :=` and delete their `build/hexo_*.o:` rules and the old `hexo-test` / `hexo-q-test` targets;
   - replace the `saaros-desktop` rule by:
```make
HEXO_LIB := hexoshield/target/release/libhexoshield.a
$(HEXO_LIB): $(wildcard hexoshield/src/*.rs) hexoshield/Cargo.toml hexoshield/assets/hexo_hero.jpg
	cd hexoshield && cargo build --release --offline
saaros-desktop: $(OBJ) $(HEXO_LIB)
	$(CC) -no-pie -o $@ $(OBJ) $(HEXO_LIB) -lm -lpthread -ldl $(WLLD)
hexo-test:
	cd hexoshield && cargo test --offline --no-default-features
```
4. **Nothing to change in C callers**: `host.c` keeps calling `hexo_poll(); hexo_ui_pump();` every frame and `kernel-track-A/src/gui.c` keeps `hexo_launch() -> hexo_ui_open()`. The Rust crate exports exactly those three symbols with the same C ABI.
5. **Toolchain**: `apt install rustc cargo` (>= 1.70). No crates are downloaded, so `--offline` works.
6. **C symbols the crate expects from the host** (all already exist in the tree): `gfx_rect gfx_rrect gfx_rrect_ring gfx_line gfx_text_aa gfx_text_width gfx_target`, `gui_ext_open gui_ext_canvas gui_ext_event gui_ext_dirty gui_ext_close gui_ext_max_w gui_ext_max_h`, `jpeg_dims jpeg_decode`, `notify_post`.
7. **Check**: `make hexo-test` (engine + quarantine), `make` (links the desktop), then `nm saaros-desktop | grep -E "hexo_(poll|ui_pump|ui_open)"` must list three `T` symbols. Headless smoke test: `SAAROS_HEADLESS=160 SAAROS_LAUNCHER=hexo SAAROS_LAUNCHER_ENTER=0 SAAROS_HEXO_SPLASH_FREEZE=2000 ./saaros-desktop`, then look at `/tmp/saaros_frame.ppm`.
8. Docs: add the v0.10.0 notes (HANDOFF.md / BUILD_STATUS.md / REGRESSION_REPORT.md of the full tree already contain them; copy the paragraphs if you integrate by hand).
9. `linux-track-B/tools/hexoshield-prototype/` (the original Python prototype) is only a design reference and is not part of the OS build.

Quarantine files live in `~/.hexoshield-quarantine` (mode 0700, copies mode 000, manifest `index.tsv`); preferences in `~/.hexoshield-settings`; history in `~/.hexoshield-history`.
