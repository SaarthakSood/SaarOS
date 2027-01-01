#!/bin/bash
# Unified SaarOS CI check script. Never hides exit codes behind pipes (AGENTS.md rule 7).
# Runs Track A host tests, Track B unit tests, and release checks.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
FAILED=0

run_step() {
    local label="$1"
    shift
    echo "=== $label ==="
    if "$@"; then
        echo "OK: $label"
    else
        local rc=$?
        echo "FAIL: $label (exit $rc)"
        FAILED=$((FAILED + 1))
    fi
}

run_step "Track B ISO bootstrap shell syntax" \
    bash -n "$ROOT/linux-track-B/tools/01_bootstrap.sh"

run_step "Track B ISO image builder shell syntax" \
    bash -n "$ROOT/linux-track-B/tools/02_make_live_iso.sh"

run_step "Track B driver checker shell syntax" \
    bash -n "$ROOT/linux-track-B/tools/check_drivers.sh"

run_step "Track A host tests (plain + ASan/UBSan)" \
    bash -c "cd '$ROOT/kernel-track-A' && tools/run_host_tests.sh all"

run_step "Track B tpad-test" \
    make -C "$ROOT/linux-track-B/hosted" tpad-test

run_step "Track B disks-test" \
    make -C "$ROOT/linux-track-B/hosted" disks-test

run_step "Track B loop-check-test" \
    make -C "$ROOT/linux-track-B/hosted" loop-check-test

run_step "Track B romount-test" \
    make -C "$ROOT/linux-track-B/hosted" romount-test

run_step "Track B pkg-test" \
    make -C "$ROOT/linux-track-B/hosted" pkg-test

run_step "Track B store-ui-test" \
    make -C "$ROOT/linux-track-B/hosted" store-ui-test

run_step "Track B update-test" \
    make -C "$ROOT/linux-track-B/hosted" update-test

run_step "Track B hexo-test" \
    make -C "$ROOT/linux-track-B/hosted" hexo-test

run_step "Track B release check" \
    bash -c "cd '$ROOT/linux-track-B' && tools/check_release.sh"

echo "=== Summary: $FAILED failed ==="
exit $((FAILED > 0 ? 1 : 0))
