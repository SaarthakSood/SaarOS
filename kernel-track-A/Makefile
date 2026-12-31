# SaarOS x86_64 (long mode). Kernel is linked as ELF64, then converted to an ELF32 wrapper because QEMU's
# multiboot loader (-kernel) refuses ELF64 images; the 32-bit boot stub switches to long mode itself.
CC      := gcc
LD      := ld
CFLAGS  := -m64 -std=gnu11 -O2 -Wall -Wextra -ffreestanding -fno-pic -fno-pie -fno-stack-protector \
           -fno-asynchronous-unwind-tables -fno-tree-loop-distribute-patterns -fcf-protection=none \
           -mno-red-zone -mgeneral-regs-only -mcmodel=small -Iinclude
UCFLAGS := $(CFLAGS) -fwrapv -Iuser
ASFLAGS := -m64
LDFLAGS := -m elf_x86_64 -T linker.ld -nostdlib -z max-page-size=0x1000 -z noexecstack
PYTHON  := python3
SHELL   := /bin/bash
.SHELLFLAGS := -o pipefail -c

# Disk-write lock (src/ata.c): physical disk writes are OFF unless built with TESTDISK=1 (QEMU/VM test builds only; never for release).
.DEFAULT_GOAL := all
TESTDISK ?= 0
# stamp is rewritten at parse time only when TESTDISK changes, so build/ata.o is recompiled exactly then
$(shell mkdir -p build; echo "TESTDISK=$(TESTDISK)" | cmp -s - build/ata.cfg || echo "TESTDISK=$(TESTDISK)" > build/ata.cfg)
build/ata.o: build/ata.cfg
ifeq ($(TESTDISK),1)
build/ata.o: CFLAGS += -DSAAROS_TEST_DISK_WRITES
endif
guard-testdisk:
	@[ "$(TESTDISK)" = 1 ] || { echo "This target writes to a (virtual) test disk. Run: make TESTDISK=1 $(MAKECMDGOALS)"; exit 1; }
guard-release:
	@[ "$(TESTDISK)" != 1 ] || { echo "Refusing: TESTDISK=1 builds must never be packaged as a release/ISO."; exit 1; }

SRC_C := $(wildcard src/*.c)
SRC_S := $(wildcard src/*.S)
OBJS  := $(patsubst src/%.c,build/%.o,$(SRC_C)) $(patsubst src/%.S,build/%.o,$(SRC_S)) build/walls.o
KERNEL64 := build/kernel64.elf
KERNEL   := build/kernel.elf
QEMU  := qemu-system-x86_64
QEMUFLAGS := -m 256 -cpu max
GRUB_MKRESCUE ?= grub-mkrescue
ISO := build/saaros_v0_9_0.iso
ISO_ROOT := build/iso-root

USER_PROGS := hello crash badptr badsys wintest calc notepad libctest settings vmtest files taskmgr
USER_BINS  := $(addprefix build/user/,$(addsuffix .bin,$(USER_PROGS)))

all: $(KERNEL)

# multiboot-loadable image (ELF32 wrapper around the 64-bit kernel)
$(KERNEL): $(KERNEL64)
	objcopy -O elf32-i386 $< $@

# Rust backends (saar_fm file manager + saar_calc calculator + saar_elf ELF64 validator), no_std, panic=abort; libm is vendored so the build is offline.
RB := ../linux-track-B/rust-backends
RUSTLIB := build/rust/release/libsaaros_rust.a
$(RUSTLIB): $(wildcard $(RB)/*/src/*.rs) $(RB)/Cargo.toml | build
	cd $(RB) && CARGO_TARGET_DIR="$(abspath build/rust)" cargo build --release --offline -p saaros_rust --no-default-features --features kernel_rt
$(KERNEL64): $(OBJS) $(RUSTLIB) linker.ld
	$(LD) $(LDFLAGS) -u saar_calc_new -u saar_calc_eval -u saar_fm_new_c -u saar_fm_search -u saar_fm_free_string -u saar_sched_add -u saar_sched_remove -u saar_sched_charge -u saar_sched_wake -u saar_sched_set_nice -u saar_sched_get_nice -u saar_sched_pick -u saar_sched_yield -u saar_tm_new -u saar_tm_update -u saar_tm_set_sort -u saar_tm_set_filter -u saar_tm_count -u saar_tm_row -u saar_tm_summary -u saar_tm_set_self -u saar_tm_can_kill -u saar_elf_validate -u saar_elf_parse -u saar_elf_strerror -o $@ $(OBJS) $(RUSTLIB)

build/%.o: src/%.c include/*.h | build
	$(CC) $(CFLAGS) -c $< -o $@

# ---- Linux compat test programs (static musl ELF64 linked inside the user window). Without musl-gcc the committed lx/prebuilt/*.elf are used.
LX_PROGS := lxhello lxsegv lxabort lxargs lxfork lxexec lxpipe lxmulti lxcow lxthread lxsig lxabi lxnice lxdyn
LX_ELFS  := $(addprefix build/lx/,$(addsuffix .elf,$(LX_PROGS)))
MUSL     := $(shell command -v musl-gcc 2>/dev/null)
# lxdyn is a glibc dynamic program: committed prebuilt only (rebuild with tools/build_dyn.sh, needs glibc 2.39 on the host)
build/lx/lxdyn.elf: lx/prebuilt/lxdyn.elf | build/lx
	cp $< $@
build/lx/%.elf: lx/%.c | build/lx
ifneq ($(MUSL),)
	$(MUSL) -static -Os -fno-pie -no-pie -fno-stack-protector -Wl,-Ttext-segment=0x800000 -Wl,-z,max-page-size=0x1000 -Wl,-z,noseparate-code -Wl,--build-id=none -o $@ $<
	cp $@ lx/prebuilt/$*.elf
else
	cp lx/prebuilt/$*.elf $@
endif
build/lxbins.o: src/lxbins.S $(LX_ELFS) lx/prebuilt/ld-linux-x86-64.so.2 lx/prebuilt/libc.so.6 lx/prebuilt/libplug.so | build
	$(CC) $(ASFLAGS) -c $< -o $@

build/userbins.o: src/userbins.S $(USER_BINS) | build
	$(CC) $(ASFLAGS) -c $< -o $@

build/%.o: src/%.S | build
	$(CC) $(ASFLAGS) -c $< -o $@

# ---- wallpapers: wallpapers/* (your originals) -> assets/wall/*.jpg (800x600 baseline) -> build/walls.S -> kernel
WALL_SRC := $(wildcard wallpapers/*)
assets/wall/.stamp: $(WALL_SRC) tools/mkwall.py
	@$(PYTHON) tools/mkwall.py wallpapers assets/wall && touch $@
build/walls.S: assets/wall/.stamp tools/mkwallS.py | build
	$(PYTHON) tools/mkwallS.py assets/wall $@
build/walls.o: build/walls.S $(wildcard assets/wall/*.jpg)
	$(CC) $(ASFLAGS) -c $< -o $@
wallpapers: build/walls.S

# ---- user programs: C -> ELF64 linked at 0x00800000 -> flat binary
build/user/crt0.o: user/crt0.S | build/user
	$(CC) $(ASFLAGS) -c $< -o $@

build/user/%.o: user/%.c user/lib.h user/libc.h | build/user
	$(CC) $(UCFLAGS) -c $< -o $@

build/user/%.elf: build/user/crt0.o build/user/%.o user/user.ld
	$(LD) -m elf_x86_64 -T user/user.ld -nostdlib -z max-page-size=0x1000 -z noexecstack --no-warn-rwx-segments -o $@ build/user/crt0.o build/user/$*.o

build/user/%.bin: build/user/%.elf
	objcopy -O binary $< $@

build build/user build/lx:
	mkdir -p $@

disk.img:
	dd if=/dev/zero of=$@ bs=1M count=16 2>/dev/null

run: $(KERNEL) disk.img
	$(QEMU) $(QEMUFLAGS) -kernel $(KERNEL) -serial stdio -drive file=disk.img,format=raw,if=ide

# BIOS/Multiboot 1 ISO for VM optical drives (requires grub-mkrescue + xorriso).
iso: guard-release iso-build
iso-build: $(KERNEL) boot/grub/grub.cfg
	@command -v $(GRUB_MKRESCUE) >/dev/null 2>&1 || { echo "Missing $(GRUB_MKRESCUE). Install GRUB PC tools and xorriso."; exit 1; }
	rm -rf $(ISO_ROOT)
	mkdir -p $(ISO_ROOT)/boot/grub
	cp $(KERNEL) $(ISO_ROOT)/boot/kernel.elf
	cp boot/grub/grub.cfg $(ISO_ROOT)/boot/grub/grub.cfg
	@for t in mformat xorriso; do command -v $$t >/dev/null || { echo "Missing $$t (apt install mtools xorriso grub-pc-bin grub-efi-amd64-bin)"; exit 1; }; done
	@[ -d /usr/lib/grub/i386-pc ] && [ -d /usr/lib/grub/x86_64-efi ] || { echo "Missing grub-pc-bin and/or grub-efi-amd64-bin: the ISO would not boot on BIOS AND UEFI"; exit 1; }
	$(GRUB_MKRESCUE) -o $(ISO) $(ISO_ROOT)
	@xorriso -indev $(ISO) -report_el_torito plain 2>/dev/null | grep -E "El Torito boot img" ; \
	  n=$$(xorriso -indev $(ISO) -report_el_torito plain 2>/dev/null | grep -c "El Torito boot img"); \
	  [ $$n -ge 2 ] && echo "ISO boots on BIOS + UEFI ($$n El Torito images)" || { echo "ISO is missing the BIOS or the UEFI boot image"; exit 1; }

# Release bundle: ISO + SHA-256 checksum in build/release/
release: iso
	mkdir -p build/release
	cp $(ISO) build/release/
	cd build/release && sha256sum $(notdir $(ISO)) > $(notdir $(ISO)).sha256 && cat $(notdir $(ISO)).sha256

# Familiar alias: build a VM-bootable BIOS ISO (not UEFI).
bootable: iso

# Boot the ISO and keep a separate IDE primary-master disk for SaarFS data.
run-iso: iso disk.img
	$(QEMU) $(QEMUFLAGS) -cdrom $(ISO) -boot d -serial stdio -drive file=disk.img,format=raw,if=ide

# Host-only directory/VFS tests use an in-memory ATA disk; useful when QEMU is unavailable.
host-fs-test: tests/host_fs_test.c tests/host_ro_stub.c src/fs.c src/vfs.c
	mkdir -p build/host
	$(CC) -std=gnu11 -O2 -Wall -Wextra -Iinclude $^ -o build/host/fs_test
	build/host/fs_test

# two boots on a fresh disk: the second proves files survive a reboot
# host-side unit tests (no QEMU needed)
test-host:
	tools/run_host_tests.sh all

test: guard-testdisk $(KERNEL)
	@rm -f build/test.img; dd if=/dev/zero of=build/test.img bs=1M count=4 2>/dev/null
	@timeout 90 $(QEMU) $(QEMUFLAGS) -kernel $(KERNEL) -append selftest -display none -serial stdio -no-reboot \
	    -drive file=build/test.img,format=raw,if=ide -device isa-debug-exit,iobase=0xf4,iosize=0x04; rc=$$?; \
	if [ $$rc -ne 33 ]; then echo "== SELFTEST FAILED (rc=$$rc) =="; exit 1; fi
	@timeout 90 $(QEMU) $(QEMUFLAGS) -kernel $(KERNEL) -append selftest-persist -display none -serial stdio -no-reboot \
	    -drive file=build/test.img,format=raw,if=ide -device isa-debug-exit,iobase=0xf4,iosize=0x04; rc=$$?; \
	if [ $$rc -eq 33 ]; then echo "== SELFTEST OK =="; else echo "== PERSISTENCE TEST FAILED (rc=$$rc) =="; exit 1; fi

# Track A installer: boot 1 partitions + formats a BLANK virtual disk (MBR type 0x53), boot 2 finds the partition; a disk with other data must be refused.
test-install: guard-testdisk $(KERNEL)
	@rm -f build/inst.img; dd if=/dev/zero of=build/inst.img bs=1M count=8 2>/dev/null
	@timeout 90 $(QEMU) $(QEMUFLAGS) -kernel $(KERNEL) -append selftest-install -display none -serial stdio -no-reboot -drive file=build/inst.img,format=raw,if=ide -device isa-debug-exit,iobase=0xf4,iosize=0x04 | grep INSTALL; [ $${PIPESTATUS[0]} -eq 33 ] || { echo "== INSTALL TEST FAILED =="; exit 1; }
	@python3 -c "d=open('build/inst.img','rb').read(512); assert d[510:512]==b'\x55\xaa' and d[450]==0x53, 'bad MBR'; print('MBR ok: type 0x53, start', int.from_bytes(d[454:458],'little'))"
	@timeout 90 $(QEMU) $(QEMUFLAGS) -kernel $(KERNEL) -append selftest-install2 -display none -serial stdio -no-reboot -drive file=build/inst.img,format=raw,if=ide -device isa-debug-exit,iobase=0xf4,iosize=0x04 | grep INSTALL; [ $${PIPESTATUS[0]} -eq 33 ] || { echo "== INSTALL TEST FAILED =="; exit 1; }
	@echo "== INSTALL TEST OK =="

# Track A: AHCI (SATA) read-only driver. Boot 1 formats+writes via IDE; boot 2 attaches the same image as an AHCI disk and reads it back.
test-ahci: guard-testdisk $(KERNEL)
	@rm -f build/test.img build/ahci.log; dd if=/dev/zero of=build/test.img bs=1M count=4 2>/dev/null
	@timeout 90 $(QEMU) $(QEMUFLAGS) -kernel $(KERNEL) -append selftest -display none -serial stdio -no-reboot \
	    -drive file=build/test.img,format=raw,if=ide -device isa-debug-exit,iobase=0xf4,iosize=0x04 >/dev/null; rc=$$?; \
	if [ $$rc -ne 33 ]; then echo "== AHCI TEST: prepare boot failed (rc=$$rc) =="; exit 1; fi
	@timeout 90 $(QEMU) $(QEMUFLAGS) -kernel $(KERNEL) -append selftest-persist -display none -serial stdio -no-reboot \
	    -drive file=build/test.img,format=raw,if=none,id=d0 -device ich9-ahci,id=ahci -device ide-hd,drive=d0,bus=ahci.0 \
	    -device isa-debug-exit,iobase=0xf4,iosize=0x04 > build/ahci.log 2>&1; rc=$$?; \
	if [ $$rc -eq 33 ] && grep -q "\[ahci\] port" build/ahci.log; then grep "\[ahci\]" build/ahci.log; echo "== AHCI TEST OK =="; else echo "== AHCI TEST FAILED (rc=$$rc) =="; tail -8 build/ahci.log; exit 1; fi

# Track A: read-only FAT volumes (rodisk.c + fat_ro.c) end to end: MBR+extended and GPT, on AHCI alone, AHCI beside an IDE system disk, and NVMe
test-rodisk: guard-testdisk $(KERNEL)
	@python3 tools/mkrodisk.py mbr build/ro-mbr.img >/dev/null && python3 tools/mkrodisk.py gpt build/ro-gpt.img >/dev/null && dd if=/dev/zero of=build/ro-sys.img bs=1M count=4 2>/dev/null
	@for t in "ahci mbr 3 solo" "ahci gpt 2 ide" "nvme gpt 2 ide"; do set -- $$t; \
	  if [ $$4 = ide ]; then SYS="-drive file=build/ro-sys.img,format=raw,if=ide"; else SYS=""; fi; \
	  if [ $$1 = ahci ]; then DEV="-drive file=build/ro-$$2.img,format=raw,if=none,id=r0 -device ich9-ahci,id=ahci -device ide-hd,drive=r0,bus=ahci.0"; \
	  else DEV="-drive file=build/ro-$$2.img,format=raw,if=none,id=r0 -device nvme,serial=rodisk,drive=r0"; fi; \
	  timeout 120 $(QEMU) $(QEMUFLAGS) -kernel $(KERNEL) -append selftest-rodisk=$$3 -display none -serial stdio -no-reboot $$SYS $$DEV \
	      -device isa-debug-exit,iobase=0xf4,iosize=0x04 > build/rodisk.log 2>&1; rc=$$?; \
	  if [ $$rc -eq 33 ] && grep -q "^RODISK PASS" build/rodisk.log; then echo "  rodisk $$1/$$2 ($$4): $$(grep -c '^\[PASS\]' build/rodisk.log) checks OK"; \
	  else echo "== RODISK TEST FAILED: $$1 $$2 $$4 (rc=$$rc) =="; grep -v "^\\[PASS\\]" build/rodisk.log | tail -15; exit 1; fi; done; echo "== RODISK TEST OK =="

# Track A: e1000 NIC against QEMU user-net (ARP reply from the 10.0.2.2 gateway)
test-e1000: guard-testdisk $(KERNEL)
	@rm -f build/e1000.log
	@timeout 60 $(QEMU) $(QEMUFLAGS) -kernel $(KERNEL) -append nettest -display none -serial stdio -no-reboot \
	    -netdev user,id=n0 -device e1000,netdev=n0 -device isa-debug-exit,iobase=0xf4,iosize=0x04 > build/e1000.log 2>&1; rc=$$?; \
	if [ $$rc -eq 33 ] && grep -q "arp reply" build/e1000.log; then grep "\[e1000\]" build/e1000.log; echo "== E1000 TEST OK =="; else echo "== E1000 TEST FAILED (rc=$$rc) =="; tail -8 build/e1000.log; exit 1; fi

# Track A: full net stack end to end (DHCP + DNS + TCP echo to a host server via 10.0.2.2:7777)
test-net: guard-testdisk $(KERNEL)
	@rm -f build/net.log; python3 tests/echo_server.py 7777 & SP=$$!; sleep 1; \
	timeout 90 $(QEMU) $(QEMUFLAGS) -kernel $(KERNEL) -append nettcp -display none -serial stdio -no-reboot \
	    -netdev user,id=n0 -device e1000,netdev=n0 -device isa-debug-exit,iobase=0xf4,iosize=0x04 > build/net.log 2>&1; rc=$$?; kill $$SP 2>/dev/null; \
	if [ $$rc -eq 33 ] && grep -q "tcp echo ok" build/net.log; then grep "\\[net\\]" build/net.log; echo "== NET TEST OK =="; else echo "== NET TEST FAILED (rc=$$rc) =="; tail -8 build/net.log; exit 1; fi

# Track A: NVMe read-only driver (same two-boot scheme as test-ahci)
test-nvme: guard-testdisk $(KERNEL)
	@rm -f build/test.img build/nvme.log; dd if=/dev/zero of=build/test.img bs=1M count=4 2>/dev/null
	@timeout 90 $(QEMU) $(QEMUFLAGS) -kernel $(KERNEL) -append selftest -display none -serial stdio -no-reboot \
	    -drive file=build/test.img,format=raw,if=ide -device isa-debug-exit,iobase=0xf4,iosize=0x04 >/dev/null; rc=$$?; \
	if [ $$rc -ne 33 ]; then echo "== NVME TEST: prepare boot failed (rc=$$rc) =="; exit 1; fi
	@timeout 90 $(QEMU) $(QEMUFLAGS) -kernel $(KERNEL) -append selftest-persist -display none -serial stdio -no-reboot \
	    -drive file=build/test.img,format=raw,if=none,id=d0 -device nvme,drive=d0,serial=saaros \
	    -device isa-debug-exit,iobase=0xf4,iosize=0x04 > build/nvme.log 2>&1; rc=$$?; \
	if [ $$rc -eq 33 ] && grep -q "\[nvme\] ns" build/nvme.log; then grep "\[nvme\]" build/nvme.log; echo "== NVME TEST OK =="; else echo "== NVME TEST FAILED (rc=$$rc) =="; tail -8 build/nvme.log; exit 1; fi

# Track A: UEFI boot (OVMF + GRUB-EFI from the ISO) must hand us a GOP framebuffer and reach the shell. Needs ovmf + grub-efi-amd64-bin + xorriso.
OVMF_CODE ?= /usr/share/OVMF/OVMF_CODE_4M.fd
OVMF_VARS ?= /usr/share/OVMF/OVMF_VARS_4M.fd
test-uefi: guard-testdisk iso-build
	@rm -f build/uefi.log build/uefi_vars.fd; cp $(OVMF_VARS) build/uefi_vars.fd
	@timeout 40 $(QEMU) -m 512 -machine q35 -cpu max -drive if=pflash,format=raw,file=$(OVMF_CODE) -drive if=pflash,format=raw,file=build/uefi_vars.fd \
	    -cdrom $(ISO) -serial file:build/uefi.log -display none -no-reboot >/dev/null 2>&1; true
	@if grep -aq "bootloader framebuffer 800x600\\|bootloader framebuffer [0-9]*x[0-9]*" build/uefi.log && grep -aq "desktop starting" build/uefi.log; then grep -a "framebuffer\|desktop starting" build/uefi.log; echo "== UEFI TEST OK =="; else echo "== UEFI TEST FAILED =="; tail -8 build/uefi.log; exit 1; fi

# Track A: USB (xHCI) keyboard. PS/2 controller is switched OFF in QEMU, so every key must arrive through USB. Needs python3.
test-usb: guard-testdisk $(KERNEL)
	@python3 tests/usb_keys.py $(KERNEL)

# v8.12 test suites ------------------------------------------------------------------------------------------------
host-stress: tests/host_fs_stress.c src/fs.c
	mkdir -p build/host
	$(CC) -std=gnu11 -O2 -Wall -Wextra -Iinclude tests/host_fs_stress.c src/fs.c -o build/host/fs_stress
	build/host/fs_stress
	build/host/fs_stress verify tests/golden/saarfs_v8_11.img

host-vfs-zip: tests/host_vfs_zip_test.c tests/host_ro_stub.c src/fs.c src/vfs.c src/zip.c
	mkdir -p build/host
	$(CC) -std=gnu11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Iinclude $^ -o build/host/vfs_zip
	build/host/vfs_zip

# QEMU boot tests through the real GRUB ISO (needs qemu-system-x86_64, grub-mkrescue, xorriso, python3-pil)
vm-test: guard-testdisk iso
	mkdir -p build/vmtest
	for s in boot gui files persist damaged compat crash linux linux2 linux3 multitask matrix; do python3 tests/vm_drive.py $$s || exit 1; done

check: all host-fs-test host-stress host-vfs-zip test vm-test

clean:
	rm -rf build

.PHONY: release all run iso bootable run-iso host-fs-test host-stress host-vfs-zip vm-test check test clean wallpapers
.SECONDARY:
