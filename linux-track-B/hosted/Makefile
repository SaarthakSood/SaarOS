# Hosted build: SaarOS desktop + native apps as a Linux program. Usage: make; SAAROS_HEADLESS=40 ./saaros-desktop (-> /tmp/saaros_frame.ppm)
K := ../../kernel-track-A
.DEFAULT_GOAL := saaros-desktop
# Wayland: the release build REQUIRES the compositor (wlhost.c + libwayland-server + xkbcommon + wayland-protocols).
#   make               -> fails with a clear message if the dev packages are missing (no silent downgrade)
#   make WAYLAND=off   -> deliberate stub build WITHOUT Wayland (Office falls back to the cage kiosk); prints a warning, marks the binary
WAYLAND ?= required
WLFOUND := $(shell pkg-config --exists wayland-server xkbcommon wayland-protocols && command -v wayland-scanner >/dev/null && echo 1)
ifeq ($(WAYLAND),off)
  WL :=
else ifeq ($(WLFOUND),1)
  WL := 1
endif
# switching WAYLAND on/off must recompile wlhost.o (stamp rewritten at parse time only when the mode changes)
$(shell mkdir -p build; echo "WL=$(WL)" | cmp -s - build/wl.cfg || echo "WL=$(WL)" > build/wl.cfg)
build/wlhost.o: build/wl.cfg
# checked when the desktop itself is built (not for the unit-test targets, which do not need Wayland)
wlcheck:
ifeq ($(WAYLAND),off)
	@echo "WARNING: WAYLAND=off: building WITHOUT the Wayland compositor. Not for release (tools/check_release.sh rejects it)." >&2
else ifneq ($(WL),1)
	@echo "ERROR: Wayland build dependencies missing. Install: libwayland-dev libxkbcommon-dev wayland-protocols (wayland-scanner included)," >&2; echo "       or build deliberately without Wayland: make WAYLAND=off" >&2; exit 1
endif
ifeq ($(WL),1)
WLCF := -DHAVE_WL $(shell pkg-config --cflags wayland-server xkbcommon) -Ibuild/wl
WLLD := $(shell pkg-config --libs wayland-server xkbcommon)
WLOBJ := build/wl/xdg-shell-protocol.o build/wl/xdg-decoration-protocol.o
WLP := $(shell pkg-config --variable=pkgdatadir wayland-protocols)
endif
SRC := gfx gui launcher_search theme_engine dirty_rect font_metrics icons jpeg wallpaper panels ctxmenu notify trash services vdrv acpi audio perf appmgr fs vfs zip syscall kbd_layouts fm_bridge tm_bridge
UAPPS := hello calc notepad files settings games
OBJ := $(SRC:%=build/%.o) build/fontbin.o build/walls.o build/icon_brave.o build/host_store.o build/store_ui.o build/pkg_helper_lib.o build/host.o build/hostin.o build/hostproc.o build/host_disks.o build/wlhost.o $(WLOBJ) $(UAPPS:%=build/uapp_%.o)
CF := -O2 -Wall -Wno-unused-function -Wno-format-truncation -fstack-protector-strong -D_FORTIFY_SOURCE=2 -fno-pie -I$(K)/include -DHOSTED
# HexoShield is written entirely in Rust (hexoshield/, no external crates): a staticlib that exports hexo_poll, hexo_ui_pump, hexo_ui_open.
HEXO_LIB := hexoshield/target/release/libhexoshield.a
$(HEXO_LIB): $(wildcard hexoshield/src/*.rs) hexoshield/Cargo.toml hexoshield/assets/hexo_hero.jpg
	cd hexoshield && cargo build --release --offline
# Rust backends (calculator + file manager engines, rust-backends/, no external crates). The desktop links the calculator through syscall SVC 14.
RB_LIB := ../rust-backends/target/release/libsaaros_rust.a
$(RB_LIB): $(wildcard ../rust-backends/*/src/*.rs) ../rust-backends/Cargo.toml
	cd ../rust-backends && cargo build --release --offline -p saaros_rust
rust-backends-test: $(RB_LIB)
	@mkdir -p build && $(CC) -O2 -Wall -I../rust-backends/include -o build/rust_backends_test ../rust-backends/tests/rust_backends_test.c $(RB_LIB) -lpthread -ldl -lm && build/rust_backends_test | tail -1
saaros-desktop: $(OBJ) $(HEXO_LIB) $(RB_LIB)
	$(CC) -no-pie -o $@ $(OBJ) $(HEXO_LIB) $(RB_LIB) -Wl,-u,saar_calc_new,-u,saar_calc_eval,-u,saar_fm_new_c,-u,saar_fm_search,-u,saar_fm_free_string -lm -lpthread -ldl $(WLLD)
# engine + quarantine tests (no root, no desktop needed); real ClamAV is used when installed
hexo-test:
	cd hexoshield && cargo test --offline --no-default-features
# every object depends on all headers, so a theme/kernel.h change can never leave a stale object (check_release.sh caught exactly this)
HDRS := $(wildcard $(K)/include/*.h) $(wildcard *.h)
build/%.o: $(K)/src/%.c $(HDRS) | build
	$(CC) $(CF) -c $< -o $@
# wallpapers: the same JPEG assets and generator as Track A; only the renderer differs (hosted wallpaper.c scaling + jpeg.c on Linux)
WALLJPG := $(wildcard $(K)/assets/wall/*.jpg)
build/walls.S: $(K)/tools/mkwallS.py $(WALLJPG) | build
	python3 $(K)/tools/mkwallS.py $(K)/assets/wall $@
build/host_store.o: host_store.c pkg_helper.h $(HDRS) | build
	$(CC) -O2 -Wall -c $< -o $@
build/store_ui.o: store_ui.c $(HDRS) | build
	$(CC) $(CF) -c $< -o $@
build/pkg_helper_lib.o: pkg_helper.c pkg_helper.h | build
	$(CC) -O2 -Wall -c $< -o $@
build/icon_brave.o: icon_brave.c $(HDRS) | build
	$(CC) $(CF) -c $< -o $@
build/walls.o: build/walls.S $(WALLJPG)
	$(CC) -c $< -o $@
build/fontbin.o: $(K)/src/fontbin.S | build
	$(CC) -c -Wa,-I,$(K) $< -o $@
build/host.o: host.c $(HDRS) | build
	$(CC) $(CF) -c $< -o $@
build/hostproc.o: hostproc.c $(HDRS) | build
	$(CC) $(CF) -c $< -o $@
build/host_disks.o: host_disks.c $(HDRS) | build
	$(CC) $(CF) -c $< -o $@
build/hostin.o: hostin.c tpad.h $(HDRS) | build
	$(CC) -O2 -fno-pie -c $< -o $@
build/user/.stamp: mkuser.py $(wildcard $(K)/user/*) | build
	python3 mkuser.py $(K)/user build/user && touch $@
build/uapp_%.o: build/user/.stamp
	$(CC) -O2 -w -fno-pie -ffreestanding -fno-builtin -Dmain=app_$*_main -Ibuild/user -I$(K)/include -c build/user/$*.c -o build/uapp_$*.o
build: wlcheck
	mkdir -p build
# loop-check-test: mock unit test of loop_check.c (no root). loop-check: real binary. loop-test: formats an image, attaches a loop device, mounts it read-only through host_disks.c (needs root, mkfs.vfat or mkfs.ext4).
loop-check-test: loop_check_test.c loop_check.c loop_check_shim.h
	@mkdir -p build && $(CC) -Wall -Wextra -o build/loop_check_test loop_check_test.c loop_check.c && build/loop_check_test
loop-check: loop_check.c host_disks.c
	@mkdir -p build && $(CC) -O2 -w -I$(K)/include -DHOSTED -DLOOP_CHECK_REAL -DSAAROS_LOOP_CHECK_MAIN -o build/loop_check loop_check.c host_disks.c
loop-test: loop-check
	bash tools/loop_mount_test.sh build/loop_check

disks-test: host_disks_test.c host_disks.c
	$(CC) -O2 -w -I$(K)/include -DHOSTED -o build/disks_test host_disks_test.c host_disks.c && build/disks_test
tpad-test: tpad_test.c tpad.h
	$(CC) -O2 -Wall -o build/tpad_test tpad_test.c && build/tpad_test
romount-test: romount_test.c romount_helper.c romount.h romount_helper.h host_disks.c
	@mkdir -p build && $(CC) -O2 -Wall -Wno-unused-function -Wno-format-truncation -I$(K)/include -DHOSTED -o build/romount_test romount_test.c romount_helper.c host_disks.c && build/romount_test
saaros-romount: romount_helper.c romount.h romount_helper.h
	$(CC) -O2 -Wall -fstack-protector-strong -D_FORTIFY_SOURCE=2 -DROMOUNT_MAIN -o $@ romount_helper.c
store-ui-test: store_ui_test.c store_ui.c host_store.c pkg_helper.c pkg_helper.h
	@mkdir -p build && $(CC) -O1 -g -Wall -Wno-unused-function -Wno-misleading-indentation -Wno-format-truncation -Wno-unused-result -fsanitize=address,undefined -I$(K)/include -I. -DHOSTED -o build/store_ui_test store_ui_test.c && build/store_ui_test

update-test: update_check_test.c update_check.h
	@mkdir -p build && $(CC) -O2 -Wall -Wextra -o build/update_check_test update_check_test.c && build/update_check_test

pkg-test: pkg_test.c pkg_helper.c pkg_helper.h
	@mkdir -p build && $(CC) -O2 -Wall -o build/pkg_test pkg_test.c pkg_helper.c && build/pkg_test
saaros-theme-policy: theme_policy_helper.c
	$(CC) -O2 -Wall -fstack-protector-strong -D_FORTIFY_SOURCE=2 -o $@ theme_policy_helper.c
theme-policy-test: theme_policy_helper.c tools/theme_policy_test.sh
	@mkdir -p build && $(CC) -O2 -Wall -DTHEME_POLICY_TEST -o build/theme_policy_test_bin theme_policy_helper.c && bash tools/theme_policy_test.sh build/theme_policy_test_bin
saaros-pkg: pkg_helper.c pkg_helper.h
	$(CC) -O2 -Wall -fstack-protector-strong -D_FORTIFY_SOURCE=2 -DPKG_MAIN -o $@ pkg_helper.c
clean:
	rm -rf build saaros-desktop saaros-romount saaros-pkg saaros-theme-policy

# Wayland compositor (wlhost.c): needs libwayland-dev libxkbcommon-dev wayland-protocols; without them the desktop still builds (Office keeps the old kiosk hand-off)
build/wl/xdg-shell-server-protocol.h: | build
	@mkdir -p build/wl && wayland-scanner server-header $(WLP)/stable/xdg-shell/xdg-shell.xml $@
build/wl/xdg-decoration-unstable-v1-server-protocol.h: | build
	@mkdir -p build/wl && wayland-scanner server-header $(WLP)/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml $@
build/wl/xdg-shell-protocol.o: | build
	@mkdir -p build/wl && wayland-scanner private-code $(WLP)/stable/xdg-shell/xdg-shell.xml build/wl/xdg-shell-protocol.c && $(CC) -O2 -w -c build/wl/xdg-shell-protocol.c -o $@
build/wl/xdg-decoration-protocol.o: | build
	@mkdir -p build/wl && wayland-scanner private-code $(WLP)/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml build/wl/xdg-decoration-protocol.c && $(CC) -O2 -w -c build/wl/xdg-decoration-protocol.c -o $@
build/wlhost.o: wlhost.c $(if $(WL),build/wl/xdg-shell-server-protocol.h build/wl/xdg-decoration-unstable-v1-server-protocol.h) $(HDRS) $(HDRS) | build
	$(CC) -O2 -Wall -Wno-unused-function -Wno-misleading-indentation -fno-pie -fstack-protector-strong -D_FORTIFY_SOURCE=2 $(WLCF) -c $< -o $@

.PHONY: wlcheck clean

