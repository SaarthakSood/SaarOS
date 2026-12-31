#!/bin/bash
# Host-side unit tests (no QEMU). Every test's REAL exit code is checked; nothing is hidden behind a pipe.
# Usage: tools/run_host_tests.sh [plain|san|all]   (default: all)
# plain = no sanitizers, san = ASan+UBSan. Failures are listed per build mode; exit status is non-zero if any test failed.
set -uo pipefail
cd "$(dirname "$0")/.."
MODE=${1:-all}; OUT=build/host-tests; mkdir -p "$OUT"
declare -a NAMES CMDS
# saar_elf (Rust) is linked from the std build of the backends staticlib
( cd ../linux-track-B/rust-backends && CARGO_TARGET_DIR="$OLDPWD/build/rust-host" cargo build --release --offline -p saaros_rust ) >"$OUT/rust-host.log" 2>&1 || { echo "FAIL rust host build (see $OUT/rust-host.log)"; exit 1; }
RUSTHOST=build/rust-host/release/libsaaros_rust.a
add() { NAMES+=("$1"); CMDS+=("$2"); }
#    name       compiler flags + sources (output name is appended)
add theme     "-DHOSTED -Iinclude -include stdarg.h tests/theme_engine_test.c src/theme_engine.c"
add kbd       "-DKBD_LAYOUTS_NO_KERNEL_H -Iinclude tests/kbd_layouts_test.c"
add lsearch   "-Iinclude tests/launcher_search_test.c src/launcher_search.c"
add elf       "-Iinclude tests/elf_parser_test.c $RUSTHOST -lpthread -ldl -lm"
add dirty     "-Iinclude tests/dirty_rect_test.c src/dirty_rect.c"
add fat       "-Iinclude tests/fat_ro_test.c src/fat_ro.c"
add notify    "-DHOSTED -Iinclude tests/notify_test.c"
add fsfuzz    "-DHOSTED -Iinclude tests/fs_fuzz_test.c src/fs.c"
add net       "-DHOSTED -Iinclude tests/net_test.c src/net.c"
add compositor "-DHOSTED -fno-pie -no-pie -Iinclude tests/compositor_damage_test.c src/dirty_rect.c src/gfx.c src/font_metrics.c"
add usb       "-DHOSTED -Iinclude tests/usb_msc_test.c src/usb_bot.c"
add acpi      "-DHOSTED -Iinclude tests/acpi_test.c src/acpi.c"
add vdrv      "-DHOSTED -Iinclude tests/vdrv_test.c src/vdrv.c"
add fsnames   "-DHOSTED -Iinclude tests/fs_names_test.c src/fs.c"
add ata-default "-DHOSTED -DATA_TEST_HOOKS -Itests/mock -Iinclude tests/ata_safety_test.c src/fs.c"
add ata-testdisk "-DHOSTED -DATA_TEST_HOOKS -DSAAROS_TEST_DISK_WRITES -Itests/mock -Iinclude tests/ata_safety_test.c src/fs.c"
failed=0; total=0
run_mode() { # $1=label $2=extra flags
  local label=$1 extra=$2 i
  for i in "${!NAMES[@]}"; do
    local n=${NAMES[$i]} exe="$OUT/$1-${NAMES[$i]}"
    total=$((total+1))
    if ! gcc -O2 -Wall -Wextra $extra ${CMDS[$i]} -o "$exe" >"$exe.build.log" 2>&1; then
      echo "FAIL [$label] $n: compile error (see $exe.build.log)"; failed=$((failed+1)); continue; fi
    "$exe" >"$exe.log" 2>&1; rc=$?
    if [ $rc -ne 0 ]; then echo "FAIL [$label] $n: exit $rc (see $exe.log)"; tail -3 "$exe.log" | sed 's/^/      /'; failed=$((failed+1))
    else echo "ok   [$label] $n: $(tail -1 "$exe.log")"; fi
  done
}
[ "$MODE" = plain ] || [ "$MODE" = all ] && run_mode plain ""
[ "$MODE" = san ]   || [ "$MODE" = all ] && run_mode san "-fsanitize=address,undefined"
echo "host tests: $((total-failed))/$total passed, $failed failed"
[ $failed -eq 0 ]
