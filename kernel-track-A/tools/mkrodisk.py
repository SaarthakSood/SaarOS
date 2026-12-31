#!/usr/bin/env python3
"""Build a FAT test disk for `make test-rodisk`.  usage: mkrodisk.py mbr|gpt OUT.img
mbr: FAT16 + FAT32 primaries + an extended partition holding one FAT16 logical  -> 3 volumes (sda1 sda2 sda5)
gpt: protective MBR + GPT with FAT32 (entry 1) and FAT16 (entry 4)                -> 2 volumes (sda1 sda4)
Every volume holds the same files, which selftest_rodisk() checks."""
import os, struct, subprocess, sys, tempfile, uuid, zlib
S = 512
def vol(path, mib, fat, spc):
    with open(path, 'wb') as f: f.truncate(mib * 1024 * 1024)
    subprocess.run(['mkfs.vfat', '-F', str(fat), '-s', str(spc), '-n', 'ROTEST', path], check=True, stdout=subprocess.DEVNULL)
    d = os.path.dirname(path)
    open(f'{d}/HELLO.TXT', 'wb').write(b'hello from fat\n')
    open(f'{d}/NOTE.TXT', 'wb').write(b'nested ok\n')
    open(f'{d}/long name file.txt', 'wb').write(b'lfn ok\n')
    open(f'{d}/BIG.BIN', 'wb').write(bytes(((i * 7 + 3) & 0xFF) for i in range(100000)))
    env = dict(os.environ, MTOOLS_SKIP_CHECK='1')
    for cmd in (['mmd', '-i', path, '::DOCS'],
                ['mcopy', '-i', path, f'{d}/HELLO.TXT', '::HELLO.TXT'],
                ['mcopy', '-i', path, f'{d}/NOTE.TXT', '::DOCS/NOTE.TXT'],
                ['mcopy', '-i', path, f'{d}/long name file.txt', '::long name file.txt'],
                ['mcopy', '-i', path, f'{d}/BIG.BIN', '::BIG.BIN']):
        subprocess.run(cmd, check=True, env=env)
    return open(path, 'rb').read()
def chs(): return b'\xfe\xff\xff'
def mbr_entry(boot, typ, start, length): return struct.pack('<B3sB3sII', boot, chs(), typ, chs(), start, length)
def put(img, lba, data): img[lba * S: lba * S + len(data)] = data
mode, out = sys.argv[1], sys.argv[2]
tmp = tempfile.mkdtemp()
v16 = vol(f'{tmp}/a.img', 8, 16, 2)
v32 = vol(f'{tmp}/b.img', 40, 32, 1)
n16, n32 = len(v16) // S, len(v32) // S
if mode == 'mbr':
    p1 = 2048; p2 = p1 + n16; ext = p2 + n32; logical = 2048; total = ext + logical + n16 + 2048
    img = bytearray(total * S)
    mbr = bytearray(512)
    mbr[446:462] = mbr_entry(0x80, 0x06, p1, n16)
    mbr[462:478] = mbr_entry(0, 0x0C, p2, n32)
    mbr[478:494] = mbr_entry(0, 0x05, ext, logical + n16 + 2048)
    mbr[510:512] = b'\x55\xaa'
    put(img, 0, mbr); put(img, p1, v16); put(img, p2, v32)
    ebr = bytearray(512)
    ebr[446:462] = mbr_entry(0, 0x06, logical, n16)
    ebr[510:512] = b'\x55\xaa'
    put(img, ext, ebr); put(img, ext + logical, v16)
else:
    first1 = 2048; first4 = first1 + n32 + 2048; total = first4 + n16 + 2048 + 64
    img = bytearray(total * S)
    mbr = bytearray(512)
    mbr[446:462] = mbr_entry(0, 0xEE, 1, min(total - 1, 0xFFFFFFFF))
    mbr[510:512] = b'\x55\xaa'
    put(img, 0, mbr)
    ents = bytearray(128 * 128)
    def ent(i, tguid, first, n):
        ents[i * 128: i * 128 + 128] = uuid.UUID(tguid).bytes_le + uuid.uuid4().bytes_le + struct.pack('<QQQ', first, first + n - 1, 0) + 'ROTEST'.encode('utf-16-le').ljust(72, b'\0')
    ent(0, 'C12A7328-F81F-11D2-BA4B-00A0C93EC93B', first1, n32)        # EFI System Partition (FAT32)
    ent(3, 'EBD0A0A2-B9E5-4433-87C0-D6A7E5D26A0E', first4, n16)        # basic data (FAT16)
    hdr = bytearray(92)
    struct.pack_into('<8sIIIIQQQQ16sQIII', hdr, 0, b'EFI PART', 0x10000, 92, 0, 0, 1, total - 1, 34, total - 34, uuid.uuid4().bytes_le, 2, 128, 128, zlib.crc32(bytes(ents)) & 0xFFFFFFFF)
    struct.pack_into('<I', hdr, 16, zlib.crc32(bytes(hdr)) & 0xFFFFFFFF)
    put(img, 1, hdr.ljust(512, b'\0')); put(img, 2, ents); put(img, first1, v32); put(img, first4, v16)
open(out, 'wb').write(img)
print(f'{out}: {mode}, {len(img) // (1024 * 1024)} MiB')
