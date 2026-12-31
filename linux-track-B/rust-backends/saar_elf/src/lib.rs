//! ELF64 validator for the SaarOS loaders. Rust port of `kernel-track-A/src/elf_parser.c`:
//! same rules, same error codes, same `elf_info_t` layout (see `include/saar_elf.h`).
//! `no_std`, no alloc, no indexing that can panic: every read is bounds-proven first.
#![no_std]
#[cfg(test)]
extern crate std;

use core::ffi::c_char;

pub const MAX_SEGMENTS: usize = 8;
pub const FLAG_X: u32 = 1;
pub const FLAG_W: u32 = 2;
pub const FLAG_R: u32 = 4;
pub const KERNEL_HALF: u64 = 0x0000_8000_0000_0000;
pub const MAX_MEMORY: u64 = 256 * 1024 * 1024;

const EHDR: u64 = 64;
const PHDR: u64 = 56;
const ET_EXEC: u16 = 2;
const ET_DYN: u16 = 3;
const EM_X86_64: u16 = 62;
const EV_CURRENT: u32 = 1;
const PT_LOAD: u32 = 1;
const PF_X: u32 = 1;
const PF_W: u32 = 2;
const PF_R: u32 = 4;

pub const OK: i32 = 0;
pub const E_MAGIC: i32 = -1;
pub const E_SHORT: i32 = -2;
pub const E_CLASS: i32 = -3;
pub const E_ENDIAN: i32 = -4;
pub const E_VERSION: i32 = -5;
pub const E_TYPE: i32 = -6;
pub const E_MACHINE: i32 = -7;
pub const E_PHENTSIZE: i32 = -8;
pub const E_PHDR: i32 = -9;
pub const E_SEGMENTS: i32 = -10;
pub const E_OVERFLOW: i32 = -11;
pub const E_FILESZ: i32 = -12;
pub const E_KERNEL: i32 = -13;
pub const E_OVERLAP: i32 = -14;
pub const E_ENTRY: i32 = -15;
pub const E_MEMORY: i32 = -16;

#[repr(C)]
#[derive(Clone, Copy, Default, PartialEq, Eq, Debug)]
pub struct ElfSeg {
    pub vaddr: u64,
    pub memsz: u64,
    pub filesz: u64,
    pub offset: u64,
    pub flags: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Default, PartialEq, Eq, Debug)]
pub struct ElfInfo {
    pub entry: u64,
    pub nseg: i32,
    pub seg: [ElfSeg; MAX_SEGMENTS],
}

/// Little-endian reads from a raw buffer. Callers prove `off + N <= len` first.
unsafe fn u16_at(p: *const u8, off: usize) -> u16 {
    u16::from_le_bytes([*p.add(off), *p.add(off + 1)])
}
unsafe fn u32_at(p: *const u8, off: usize) -> u32 {
    u32::from_le_bytes([*p.add(off), *p.add(off + 1), *p.add(off + 2), *p.add(off + 3)])
}
unsafe fn u64_at(p: *const u8, off: usize) -> u64 {
    (u32_at(p, off) as u64) | ((u32_at(p, off + 4) as u64) << 32)
}

fn range_valid(offset: u64, size: u64, limit: u64) -> bool {
    offset <= limit && size <= limit - offset
}
fn overlap(a: u64, asz: u64, b: u64, bsz: u64) -> bool {
    a < b + bsz && b < a + asz // callers guarantee end <= KERNEL_HALF, so no overflow
}

/// # Safety
/// `eh` must point to at least 64 readable bytes when `file_len >= 64`; `phtab` is only read
/// after `phoff + phnum*56 <= file_len` is proven, and then must hold `phnum*56` readable bytes.
/// `out` must be null or point to a writable `ElfInfo`.
#[no_mangle]
pub unsafe extern "C" fn saar_elf_validate(
    eh: *const u8,
    phtab: *const u8,
    file_len: u64,
    out: *mut ElfInfo,
) -> i32 {
    if out.is_null() {
        return E_SHORT;
    }
    *out = ElfInfo::default();
    if eh.is_null() || phtab.is_null() || file_len < EHDR {
        return E_SHORT;
    }
    if *eh != 0x7F || *eh.add(1) != b'E' || *eh.add(2) != b'L' || *eh.add(3) != b'F' {
        return E_MAGIC;
    }
    if *eh.add(4) != 2 {
        return E_CLASS;
    }
    if *eh.add(5) != 1 {
        return E_ENDIAN;
    }
    if *eh.add(6) != EV_CURRENT as u8 {
        return E_VERSION;
    }
    let (ty, machine) = (u16_at(eh, 16), u16_at(eh, 18));
    if ty != ET_EXEC && ty != ET_DYN {
        return E_TYPE;
    }
    if machine != EM_X86_64 {
        return E_MACHINE;
    }
    if u32_at(eh, 20) != EV_CURRENT {
        return E_VERSION;
    }
    let (entry, phoff) = (u64_at(eh, 24), u64_at(eh, 32));
    let (phentsize, phnum) = (u16_at(eh, 54), u16_at(eh, 56));
    if phentsize as u64 != PHDR {
        return E_PHENTSIZE;
    }
    let table = phnum as u64 * PHDR;
    if phoff.checked_add(table).is_none() {
        return E_OVERFLOW;
    }
    if !range_valid(phoff, table, file_len) {
        return E_PHDR;
    }

    let mut r = ElfInfo::default();
    r.entry = entry;
    let mut n = 0usize;
    let mut total: u64 = 0;
    let mut entry_ok = false;
    for i in 0..phnum as usize {
        let ph = phtab.add(i * PHDR as usize);
        if u32_at(ph, 0) != PT_LOAD {
            continue;
        }
        let flags = u32_at(ph, 4);
        let (off, vaddr, filesz, memsz) = (u64_at(ph, 8), u64_at(ph, 16), u64_at(ph, 32), u64_at(ph, 40));
        if memsz == 0 {
            continue;
        }
        if n >= MAX_SEGMENTS {
            return E_SEGMENTS;
        }
        if off.checked_add(filesz).is_none() {
            return E_OVERFLOW;
        }
        if !range_valid(off, filesz, file_len) {
            return E_SEGMENTS;
        }
        if filesz > memsz {
            return E_FILESZ;
        }
        let vend = match vaddr.checked_add(memsz) {
            Some(v) => v,
            None => return E_OVERFLOW,
        };
        if vaddr >= KERNEL_HALF || vend > KERNEL_HALF {
            return E_KERNEL;
        }
        if memsz > MAX_MEMORY - total {
            return E_MEMORY;
        }
        total += memsz;
        let mut j = 0;
        while j < n {
            if overlap(vaddr, memsz, r.seg[j].vaddr, r.seg[j].memsz) {
                return E_OVERLAP;
            }
            j += 1;
        }
        r.seg[n] = ElfSeg {
            vaddr,
            memsz,
            filesz,
            offset: off,
            flags: (if flags & PF_X != 0 { FLAG_X } else { 0 })
                | (if flags & PF_W != 0 { FLAG_W } else { 0 })
                | (if flags & PF_R != 0 { FLAG_R } else { 0 }),
        };
        if flags & PF_X != 0 && entry >= vaddr && entry < vend {
            entry_ok = true;
        }
        n += 1;
    }
    if n == 0 {
        return E_SEGMENTS;
    }
    if !entry_ok {
        return E_ENTRY;
    }
    r.nseg = n as i32;
    *out = r;
    OK
}

/// # Safety
/// `img` must be null or point to `len` readable bytes; `out` null or writable.
#[no_mangle]
pub unsafe extern "C" fn saar_elf_parse(img: *const u8, len: usize, out: *mut ElfInfo) -> i32 {
    if out.is_null() {
        return E_SHORT;
    }
    if img.is_null() || (len as u64) < EHDR {
        *out = ElfInfo::default();
        return E_SHORT;
    }
    let phoff = u64_at(img, 32);
    let table = u16_at(img, 56) as u64 * PHDR;
    let ok = phoff.checked_add(table).is_some() && range_valid(phoff, table, len as u64);
    let pt = if ok { img.add(phoff as usize) } else { img }; // never read when out of range
    saar_elf_validate(img, pt, len as u64, out)
}

#[no_mangle]
pub extern "C" fn saar_elf_strerror(e: i32) -> *const c_char {
    let s: &'static [u8] = match e {
        OK => b"Success\0",
        E_MAGIC => b"Invalid ELF magic\0",
        E_SHORT => b"Null argument or file too short\0",
        E_CLASS => b"Not ELF64\0",
        E_ENDIAN => b"Not little-endian\0",
        E_VERSION => b"Unsupported ELF version\0",
        E_TYPE => b"Unsupported ELF type\0",
        E_MACHINE => b"Unsupported architecture\0",
        E_PHENTSIZE => b"Invalid program header entry size\0",
        E_PHDR => b"Program header table out of bounds\0",
        E_SEGMENTS => b"Invalid or excessive load segments\0",
        E_OVERFLOW => b"Integer overflow\0",
        E_FILESZ => b"File size exceeds memory size\0",
        E_KERNEL => b"Segment enters kernel address space\0",
        E_OVERLAP => b"Overlapping load segments\0",
        E_ENTRY => b"Entry point outside executable segment\0",
        E_MEMORY => b"Memory requirement exceeds 256 MB\0",
        _ => b"Unknown ELF error\0",
    };
    s.as_ptr() as *const c_char
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::vec;
    use std::vec::Vec;

    fn img(entry: u64, vaddr: u64, filesz: u64, memsz: u64, flags: u32) -> Vec<u8> {
        let mut v = vec![0u8; 256];
        v[..4].copy_from_slice(b"\x7fELF");
        v[4] = 2;
        v[5] = 1;
        v[6] = 1;
        v[16..18].copy_from_slice(&2u16.to_le_bytes());
        v[18..20].copy_from_slice(&62u16.to_le_bytes());
        v[20..24].copy_from_slice(&1u32.to_le_bytes());
        v[24..32].copy_from_slice(&entry.to_le_bytes());
        v[32..40].copy_from_slice(&64u64.to_le_bytes());
        v[54..56].copy_from_slice(&56u16.to_le_bytes());
        v[56..58].copy_from_slice(&1u16.to_le_bytes());
        let p = 64;
        v[p..p + 4].copy_from_slice(&1u32.to_le_bytes());
        v[p + 4..p + 8].copy_from_slice(&flags.to_le_bytes());
        v[p + 8..p + 16].copy_from_slice(&128u64.to_le_bytes());
        v[p + 16..p + 24].copy_from_slice(&vaddr.to_le_bytes());
        v[p + 32..p + 40].copy_from_slice(&filesz.to_le_bytes());
        v[p + 40..p + 48].copy_from_slice(&memsz.to_le_bytes());
        v
    }
    fn parse(v: &[u8]) -> (i32, ElfInfo) {
        let mut o = ElfInfo::default();
        let r = unsafe { saar_elf_parse(v.as_ptr(), v.len(), &mut o) };
        (r, o)
    }

    #[test]
    fn good() {
        let (r, o) = parse(&img(0x400000, 0x400000, 4, 16, PF_R | PF_X));
        assert_eq!(r, OK);
        assert_eq!((o.nseg, o.entry, o.seg[0].filesz, o.seg[0].memsz), (1, 0x400000, 4, 16));
        assert_eq!(o.seg[0].flags, FLAG_R | FLAG_X);
    }
    #[test]
    fn rejects() {
        let g = || img(0x400000, 0x400000, 4, 16, PF_R | PF_X);
        let mut v = g(); v[0] = 0; assert_eq!(parse(&v).0, E_MAGIC);
        let mut v = g(); v[4] = 1; assert_eq!(parse(&v).0, E_CLASS);
        let mut v = g(); v[18] = 3; assert_eq!(parse(&v).0, E_MACHINE);
        let mut v = g(); v[54] = 55; assert_eq!(parse(&v).0, E_PHENTSIZE);
        assert_eq!(parse(&img(0x400000, u64::MAX - 8, 4, 16, PF_R | PF_X)).0, E_OVERFLOW);
        assert_eq!(parse(&img(0x400000, KERNEL_HALF, 4, 16, PF_R | PF_X)).0, E_KERNEL);
        assert_eq!(parse(&img(0x400000, 0x400000, 32, 16, PF_R | PF_X)).0, E_FILESZ);
        assert_eq!(parse(&img(0x500000, 0x400000, 4, 16, PF_R | PF_X)).0, E_ENTRY);
        assert_eq!(parse(&img(0x400000, 0x400000, 4, 16, PF_R)).0, E_ENTRY);
        assert_eq!(parse(&img(0x400000, 0x400000, 4, MAX_MEMORY + 1, PF_R | PF_X)).0, E_MEMORY);
        assert_eq!(parse(&img(0x400000, 0x400000, 4000, 4000, PF_R | PF_X)).0, E_SEGMENTS);
        assert_eq!(parse(&img(0x400000, 0x400000, 0, 0, PF_R | PF_X)).0, E_SEGMENTS);
    }
    #[test]
    fn nulls_and_clean_output() {
        let mut o = ElfInfo::default();
        assert_eq!(unsafe { saar_elf_parse(core::ptr::null(), 100, &mut o) }, E_SHORT);
        assert_eq!(unsafe { saar_elf_parse([0u8; 8].as_ptr(), 8, core::ptr::null_mut()) }, E_SHORT);
        o.seg[3].vaddr = 0xAA;
        let v = img(0x500000, 0x400000, 4, 16, PF_R | PF_X);
        let r = unsafe { saar_elf_parse(v.as_ptr(), v.len(), &mut o) };
        assert_eq!(r, E_ENTRY);
        assert_eq!(o, ElfInfo::default());
    }
    #[test]
    fn validate_uses_true_file_len() {
        let v = img(0x400000, 0x400000, 4, 16, PF_R | PF_X);
        let mut o = ElfInfo::default();
        let mut f = |len| unsafe { saar_elf_validate(v.as_ptr(), v.as_ptr().add(64), len, &mut o) };
        assert_eq!(f(256), OK);
        assert_eq!(f(64), E_PHDR);
        assert_eq!(f(1 << 30), OK);
    }
    #[test]
    fn fuzz_never_accepts_bad_segment() {
        let base = img(0x400000, 0x400000, 4, 16, PF_R | PF_X);
        let mut s: u64 = 0x1234_5678_9abc_def0;
        for _ in 0..200_000 {
            let mut v = base.clone();
            for _ in 0..4 {
                s ^= s << 13; s ^= s >> 7; s ^= s << 17;
                let i = (s as usize) % v.len();
                v[i] = (s >> 32) as u8;
            }
            let len = 64 + (s as usize >> 8) % (v.len() - 63);
            let (r, o) = parse(&v[..len]);
            if r == OK {
                for k in 0..o.nseg as usize {
                    let g = o.seg[k];
                    assert!(g.offset + g.filesz <= len as u64);
                    assert!(g.vaddr + g.memsz <= KERNEL_HALF);
                }
            }
        }
    }
    #[test]
    fn strerror() {
        let s = unsafe { core::ffi::CStr::from_ptr(saar_elf_strerror(E_OVERLAP)) };
        assert_eq!(s.to_str().unwrap(), "Overlapping load segments");
    }
}
