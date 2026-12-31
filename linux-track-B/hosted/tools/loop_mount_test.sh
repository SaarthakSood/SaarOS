#!/usr/bin/env bash
# Real loop-device test of the read-only disk code. Usage (as root): tools/loop_mount_test.sh build/loop_check   (or make loop-test)
# Makes a 16 MB image (vfat, or ext4 if mkfs.vfat is missing) with /hello.txt and /dir/a.txt, attaches it to a loop device,
# runs the checker with SAAROS_TEST_ALLOW_LOOP=1 and LOOP_DEV=<device>, and always cleans up.
set -Eeuo pipefail
TEST_BIN="${1:-${HOST_DISKS_TEST_BIN:-build/loop_check}}"
IMAGE=""; LOOP_DEV=""; RW_MOUNT=""; TEMP_DIR=""
cleanup() {
    local status=$?; trap - EXIT INT TERM; set +e
    [[ -n "$RW_MOUNT" ]] && mountpoint -q "$RW_MOUNT" && umount "$RW_MOUNT"
    [[ -n "$(basename "${LOOP_DEV:-}")" && -n "$LOOP_DEV" ]] && umount "/run/saaros-ro/$(basename "$LOOP_DEV")" 2>/dev/null
    [[ -n "$LOOP_DEV" ]] && losetup -d "$LOOP_DEV"
    [[ -n "$TEMP_DIR" ]] && rm -rf -- "$TEMP_DIR"
    [[ $status -eq 0 ]] && echo "[PASS] cleanup done" || echo "[FAIL] test failed (exit $status), cleanup attempted"
    exit "$status"
}
trap cleanup EXIT; trap 'exit 130' INT; trap 'exit 143' TERM
fail() { echo "[FAIL] $*" >&2; exit 1; }
[[ $EUID -eq 0 ]] || fail "run as root"
[[ -x "$TEST_BIN" ]] || fail "test binary missing or not executable: $TEST_BIN (run: make loop-check)"
for c in truncate losetup mount umount mountpoint mktemp; do command -v "$c" >/dev/null || fail "missing command: $c"; done
if command -v mkfs.vfat >/dev/null; then FS=vfat; elif command -v mkfs.fat >/dev/null; then FS=vfat; elif command -v mkfs.ext4 >/dev/null; then FS=ext4; else fail "need mkfs.vfat or mkfs.ext4"; fi
TEMP_DIR="$(mktemp -d /tmp/saaros-loop-test.XXXXXX)"; IMAGE="$TEMP_DIR/disk.img"; RW_MOUNT="$TEMP_DIR/rw"; mkdir -p "$RW_MOUNT"
truncate -s 16M "$IMAGE"
if [[ $FS == vfat ]]; then (command -v mkfs.vfat >/dev/null && mkfs.vfat -F 16 -n SAARTEST "$IMAGE" || mkfs.fat -F 16 -n SAARTEST "$IMAGE") >/dev/null; else mkfs.ext4 -F -q "$IMAGE"; fi
echo "[INFO] filesystem: $FS"
mount -o loop,rw "$IMAGE" "$RW_MOUNT" || fail "could not mount image read-write (needs a privileged environment)"
printf '%s' 'hello saaros' > "$RW_MOUNT/hello.txt"; mkdir -p "$RW_MOUNT/dir"; printf '%s' 'saaros directory test' > "$RW_MOUNT/dir/a.txt"
sync; umount "$RW_MOUNT"
LOOP_DEV="$(losetup --find --show "$IMAGE")" || fail "losetup failed"
echo "[INFO] attached $LOOP_DEV"
SAAROS_ROMOUNT_DIRECT=1 SAAROS_TEST_ALLOW_LOOP=1 LOOP_DEV="$LOOP_DEV" "$TEST_BIN" || fail "checker reported failure"
echo "[PASS] loop mount test"
