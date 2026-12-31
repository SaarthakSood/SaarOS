#!/bin/bash
# Regression test for saaros-integrity on a staged fake rootfs: every tamper below must be reported, a clean tree must pass.
# Covers the gaps found by the external stress test (symlinks, empty-directory removal) plus earlier cases.
set -uo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; fails=0
mk() { rm -rf "$T/r" "$T/o"; mkdir -p "$T/r/etc/iwd/emptydir" && "$HERE/stage_rootfs.sh" "$T/r" "$T/o" >/dev/null || { echo "staging failed"; exit 2; }; }
chk() { SAAROS_ROOT="$T/r" SAAROS_FLAG="$T/flag" "$T/r/usr/local/sbin/saaros-integrity" 2>&1; return ${PIPESTATUS[0]}; }
expect_fail() { local name=$1 pat=$2 out; out=$(chk); rc=$?; if [ $rc -eq 1 ] && grep -q -e "$pat" <<<"$out" && [ -s "$T/flag" ]; then echo "PASS detected: $name"; else echo "FAIL not detected: $name (rc=$rc) $out"; fails=$((fails+1)); fi; }
mk; out=$(chk); [ $? -eq 0 ] && echo "PASS clean tree: $out" || { echo "FAIL clean tree: $out"; fails=$((fails+1)); }
R=$T/r
echo evil >> $R/usr/local/bin/saaros-desktop;               expect_fail "swapped binary" "saaros-desktop: FAILED"; mk
echo evil >> $R/usr/local/sbin/saaros-romount;              expect_fail "swapped root helper" "saaros-romount: FAILED"; mk
sed -i 's/^User=saaros/User=root/' $R/etc/systemd/system/saaros-desktop.service; expect_fail "unit edited to User=root" "saaros-desktop.service: FAILED"; mk
echo '#!/bin/sh' > $R/usr/local/bin/dropper;                expect_fail "dropped extra file" "UNEXPECTED FILE: usr/local/bin/dropper"; mk
rm $R/usr/local/bin/saaros-store;                           expect_fail "deleted file" "saaros-store"; mk
rm $R/usr/local/bin/saaros-store; ln -s /bin/sh $R/usr/local/bin/saaros-store; expect_fail "file replaced by symlink" "saaros-store"; mk
ln -s /bin/sh $R/usr/local/bin/helper;                      expect_fail "new symlink" "SYMLINK CHANGED/NEW: usr/local/bin/helper"; mk
l=$(find $R/etc/systemd/system -type l | head -1); ln -sfn /tmp/evil.service "$l"; expect_fail "symlink retargeted" "SYMLINK CHANGED/NEW"; mk
l=$(find $R/etc/systemd/system -type l | head -1); rm "$l";  expect_fail "symlink removed" "SYMLINK REMOVED"; mk
rmdir $R/etc/iwd/emptydir;                                  expect_fail "empty directory removed" "DIRECTORY MISSING: etc/iwd/emptydir"; mk
mkdir $R/usr/local/bin/hidden;                              expect_fail "new directory" "UNEXPECTED DIRECTORY: usr/local/bin/hidden"; mk
rm $R/usr/local/share/saaros/manifest.links;                expect_fail "link manifest deleted" "manifest missing"; mk
[ $fails -eq 0 ] && echo "integrity tests: all passed" || { echo "integrity tests: $fails FAILED"; exit 1; }
