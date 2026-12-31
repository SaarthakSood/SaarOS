#!/bin/sh
# Runs every SaarOS v8.12 test suite and writes results/test_results.txt (real output, nothing summarised by hand).
# Needs: gcc, make, qemu-system-x86_64, grub-mkrescue + grub-pc-bin, xorriso, python3 + python3-pil.
cd "$(dirname "$0")/.." || exit 1
mkdir -p results evidence; : > results/test_results.txt
run() { echo "##### $1" | tee -a results/test_results.txt; shift; "$@" 2>&1 | grep -av "Deprecat\|getdata" | tee -a results/test_results.txt; }
make clean >/dev/null 2>&1
make -j4 > results/build.log 2>&1; echo "build warnings: $(grep -c 'warning:' results/build.log)" | tee -a results/test_results.txt
run "host: v8.11 VFS tests"            make host-fs-test
run "host: SaarFS power-cut/fuzz/damage/compat" make host-stress
run "host: VFS tree + ZIP (ASan/UBSan)" make host-vfs-zip
run "QEMU: kernel selftest + reboot persistence" make test
run "QEMU: read-only FAT volumes (MBR+extended, GPT; AHCI, NVMe)" make test-rodisk
make iso >/dev/null 2>&1
for s in boot gui files persist damaged compat crash linux linux2 linux3 multitask matrix; do run "QEMU+GRUB ISO: $s" python3 tests/vm_drive.py $s; done
cp build/vmtest/*.png evidence/ 2>/dev/null; cp build/vmtest/*.serial.log evidence/ 2>/dev/null; cp build/host_pack.zip evidence/ 2>/dev/null
echo "##### TOTALS" | tee -a results/test_results.txt
echo "PASS lines: $(grep -c '^\[ OK \]\|^\[PASS\]' results/test_results.txt)   FAIL lines: $(grep -c '^\[FAIL\]' results/test_results.txt)" | tee -a results/test_results.txt
