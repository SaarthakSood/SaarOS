//! Bridge to the C kernel VFS. The kernel fills a `SaarVfsOps` table with
//! callbacks; every callback returns 0 on success or `-code` (see `FsError`).
use crate::vfs::*;
use alloc::{ffi::CString, string::String, vec, vec::Vec};
use core::ffi::{c_char, c_void, CStr};

#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct SaarMeta {
    /// 0 = file, 1 = directory
    pub kind: i32,
    pub size: u64,
    pub modified: u64,
}

#[repr(C)]
pub struct SaarVfsOps {
    pub ctx: *mut c_void,
    pub stat: unsafe extern "C" fn(*mut c_void, *const c_char, *mut SaarMeta) -> i32,
    /// Entry `index` of directory `path`: write NUL-terminated name into buf.
    /// Return 0 = ok, 1 = no more entries, <0 = -error.
    pub read_dir_at:
        unsafe extern "C" fn(*mut c_void, *const c_char, u32, *mut c_char, usize, *mut SaarMeta) -> i32,
    /// Read up to `len` bytes at `offset`; store count in *got (0 = EOF).
    pub read: unsafe extern "C" fn(*mut c_void, *const c_char, u64, *mut u8, usize, *mut usize) -> i32,
    /// Create/overwrite the whole file.
    pub write: unsafe extern "C" fn(*mut c_void, *const c_char, *const u8, usize) -> i32,
    pub mkdir: unsafe extern "C" fn(*mut c_void, *const c_char) -> i32,
    pub remove_file: unsafe extern "C" fn(*mut c_void, *const c_char) -> i32,
    pub remove_dir: unsafe extern "C" fn(*mut c_void, *const c_char) -> i32,
    pub rename: unsafe extern "C" fn(*mut c_void, *const c_char, *const c_char) -> i32,
}

pub struct CBackend {
    ops: SaarVfsOps,
}

impl CBackend {
    /// # Safety
    /// All callbacks and `ctx` must stay valid for the lifetime of the backend.
    pub unsafe fn new(ops: SaarVfsOps) -> Self {
        CBackend { ops }
    }
}

fn cp(p: &str) -> Result<CString> {
    CString::new(p).map_err(|_| FsError::Invalid)
}

fn rc(r: i32) -> Result<()> {
    if r == 0 {
        Ok(())
    } else {
        Err(FsError::from_code(-r))
    }
}

fn to_meta(m: &SaarMeta) -> Meta {
    Meta { kind: if m.kind == 1 { Kind::Dir } else { Kind::File }, size: m.size, modified: m.modified }
}

impl Backend for CBackend {
    fn stat(&self, p: &str) -> Result<Meta> {
        let c = cp(p)?;
        let mut m = SaarMeta::default();
        rc(unsafe { (self.ops.stat)(self.ops.ctx, c.as_ptr(), &mut m) })?;
        Ok(to_meta(&m))
    }

    fn read_dir(&self, p: &str) -> Result<Vec<Entry>> {
        let c = cp(p)?;
        let mut out = Vec::new();
        let mut idx = 0u32;
        loop {
            let mut buf = [0 as c_char; 256];
            let mut m = SaarMeta::default();
            let r = unsafe { (self.ops.read_dir_at)(self.ops.ctx, c.as_ptr(), idx, buf.as_mut_ptr(), buf.len(), &mut m) };
            idx += 1;
            if r == 1 {
                break;
            }
            rc(r)?;
            let name = unsafe { CStr::from_ptr(buf.as_ptr()) }.to_string_lossy();
            if name == "." || name == ".." || name.is_empty() {
                continue;
            }
            out.push(Entry { name: String::from(name), meta: to_meta(&m) });
        }
        Ok(out)
    }

    fn read_file(&self, p: &str) -> Result<Vec<u8>> {
        let meta = self.stat(p)?;
        if meta.kind == Kind::Dir {
            return Err(FsError::IsDir);
        }
        let c = cp(p)?;
        let mut buf = vec![0u8; meta.size as usize];
        let mut off = 0usize;
        while off < buf.len() {
            let mut got = 0usize;
            rc(unsafe {
                (self.ops.read)(self.ops.ctx, c.as_ptr(), off as u64, buf.as_mut_ptr().add(off), buf.len() - off, &mut got)
            })?;
            if got == 0 {
                break;
            }
            off += got;
        }
        buf.truncate(off);
        Ok(buf)
    }

    fn write_file(&mut self, p: &str, data: &[u8]) -> Result<()> {
        let c = cp(p)?;
        rc(unsafe { (self.ops.write)(self.ops.ctx, c.as_ptr(), data.as_ptr(), data.len()) })
    }

    fn create_dir(&mut self, p: &str) -> Result<()> {
        let c = cp(p)?;
        rc(unsafe { (self.ops.mkdir)(self.ops.ctx, c.as_ptr()) })
    }

    fn remove_file(&mut self, p: &str) -> Result<()> {
        let c = cp(p)?;
        rc(unsafe { (self.ops.remove_file)(self.ops.ctx, c.as_ptr()) })
    }

    fn remove_dir(&mut self, p: &str) -> Result<()> {
        let c = cp(p)?;
        rc(unsafe { (self.ops.remove_dir)(self.ops.ctx, c.as_ptr()) })
    }

    fn rename(&mut self, from: &str, to: &str) -> Result<()> {
        let (a, b) = (cp(from)?, cp(to)?);
        rc(unsafe { (self.ops.rename)(self.ops.ctx, a.as_ptr(), b.as_ptr()) })
    }
}
