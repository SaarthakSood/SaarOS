//! C ABI. Strings returned as `char*` are heap-allocated by Rust: free them with
//! `saar_fm_free_string`. Integer-returning functions give 0 / >=0 on success and
//! `-code` on failure (codes = `FsError`). `saar_fm_last_error()` gives the last code.
use crate::cbackend::{CBackend, SaarVfsOps};
use crate::json;
use crate::manager::{FileManager, ListOptions, SortKey};
use crate::memfs::MemFs;
use crate::vfs::FsError;
use alloc::{boxed::Box, ffi::CString, string::{String, ToString}, vec::Vec};
use core::ffi::{c_char, CStr};
use core::ptr::null_mut;

pub struct FmHandle {
    fm: FileManager,
    last_err: i32,
}

fn boxed(fm: FileManager) -> *mut FmHandle {
    Box::into_raw(Box::new(FmHandle { fm, last_err: 0 }))
}

unsafe fn cstr<'a>(p: *const c_char) -> Option<&'a str> {
    if p.is_null() {
        None
    } else {
        CStr::from_ptr(p).to_str().ok()
    }
}

fn str_out(h: &mut FmHandle, r: Result<String, FsError>) -> *mut c_char {
    match r {
        Ok(s) => match CString::new(s) {
            Ok(c) => {
                h.last_err = 0;
                c.into_raw()
            }
            Err(_) => {
                h.last_err = FsError::Invalid.code();
                null_mut()
            }
        },
        Err(e) => {
            h.last_err = e.code();
            null_mut()
        }
    }
}

fn code_out(h: &mut FmHandle, r: Result<(), FsError>) -> i32 {
    match r {
        Ok(()) => {
            h.last_err = 0;
            0
        }
        Err(e) => {
            h.last_err = e.code();
            -e.code()
        }
    }
}

/// Unwrap handle + string args or return `$d`.
macro_rules! hnd {
    ($p:expr, $d:expr) => {
        match unsafe { $p.as_mut() } {
            Some(h) => h,
            None => return $d,
        }
    };
}
macro_rules! arg {
    ($p:expr, $h:expr, $d:expr) => {
        match unsafe { cstr($p) } {
            Some(s) => s,
            None => {
                $h.last_err = FsError::Invalid.code();
                return $d;
            }
        }
    };
}

// ---------- lifecycle ----------

#[no_mangle]
pub extern "C" fn saar_fm_new_mem() -> *mut FmHandle {
    boxed(FileManager::new(Box::new(MemFs::new())))
}

/// Sandboxed host directory (only when built with the `std` feature).
#[cfg(feature = "std")]
#[no_mangle]
pub unsafe extern "C" fn saar_fm_new_host(root: *const c_char) -> *mut FmHandle {
    let Some(r) = cstr(root) else { return null_mut() };
    match crate::hostfs::HostFs::new(r) {
        Ok(fs) => boxed(FileManager::new(Box::new(fs))),
        Err(_) => null_mut(),
    }
}

/// File manager on top of the kernel VFS (callback table is copied).
#[no_mangle]
pub unsafe extern "C" fn saar_fm_new_c(ops: *const SaarVfsOps) -> *mut FmHandle {
    if ops.is_null() {
        return null_mut();
    }
    let o = core::ptr::read(ops);
    boxed(FileManager::new(Box::new(CBackend::new(o))))
}

#[no_mangle]
pub unsafe extern "C" fn saar_fm_free(h: *mut FmHandle) {
    if !h.is_null() {
        drop(Box::from_raw(h));
    }
}

#[no_mangle]
pub unsafe extern "C" fn saar_fm_free_string(s: *mut c_char) {
    if !s.is_null() {
        drop(CString::from_raw(s));
    }
}

#[no_mangle]
pub unsafe extern "C" fn saar_fm_last_error(h: *mut FmHandle) -> i32 {
    let h = hnd!(h, -1);
    h.last_err
}

/// Static NUL-terminated message for an error code (do not free).
#[no_mangle]
pub extern "C" fn saar_fm_error_message(code: i32) -> *const c_char {
    let m: &'static str = match code.abs() {
        0 => "ok\0",
        1 => "not found\0",
        2 => "already exists\0",
        3 => "not a directory\0",
        4 => "is a directory\0",
        5 => "directory not empty\0",
        6 => "invalid argument\0",
        7 => "permission denied\0",
        9 => "buffer too small\0",
        _ => "i/o error\0",
    };
    m.as_ptr() as *const c_char
}

// ---------- navigation / listing ----------

#[no_mangle]
pub unsafe extern "C" fn saar_fm_cwd(h: *mut FmHandle) -> *mut c_char {
    let h = hnd!(h, null_mut());
    let s = h.fm.cwd().to_string();
    str_out(h, Ok(s))
}

#[no_mangle]
pub unsafe extern "C" fn saar_fm_chdir(h: *mut FmHandle, path: *const c_char) -> i32 {
    let h = hnd!(h, -6);
    let p = arg!(path, h, -6);
    let r = h.fm.chdir(p);
    code_out(h, r)
}

#[no_mangle]
pub unsafe extern "C" fn saar_fm_back(h: *mut FmHandle) -> i32 {
    let h = hnd!(h, -6);
    let r = h.fm.go_back();
    code_out(h, r)
}

#[no_mangle]
pub unsafe extern "C" fn saar_fm_forward(h: *mut FmHandle) -> i32 {
    let h = hnd!(h, -6);
    let r = h.fm.go_forward();
    code_out(h, r)
}

#[no_mangle]
pub unsafe extern "C" fn saar_fm_up(h: *mut FmHandle) -> i32 {
    let h = hnd!(h, -6);
    let r = h.fm.go_up();
    code_out(h, r)
}

/// sort: 0 name, 1 size, 2 modified, 3 type. `filter` may be NULL.
/// Returns JSON: [{"name","kind":"file|dir","size","modified"}, ...]
#[no_mangle]
pub unsafe extern "C" fn saar_fm_list(
    h: *mut FmHandle,
    path: *const c_char,
    sort: i32,
    descending: i32,
    show_hidden: i32,
    filter: *const c_char,
) -> *mut c_char {
    let h = hnd!(h, null_mut());
    let p = arg!(path, h, null_mut());
    let opts = ListOptions {
        sort: SortKey::from_i32(sort),
        descending: descending != 0,
        show_hidden: show_hidden != 0,
        filter: cstr(filter).filter(|s| !s.is_empty()).map(String::from),
    };
    let r = h.fm.list(p, &opts).map(|v| json::entries(&v));
    str_out(h, r)
}

#[no_mangle]
pub unsafe extern "C" fn saar_fm_stat(h: *mut FmHandle, path: *const c_char) -> *mut c_char {
    let h = hnd!(h, null_mut());
    let p = arg!(path, h, null_mut());
    let full = h.fm.resolve(p);
    let r = h.fm.stat(p).map(|m| json::meta(&full, &m));
    str_out(h, r)
}

#[no_mangle]
pub unsafe extern "C" fn saar_fm_dir_size(h: *mut FmHandle, path: *const c_char, out: *mut u64) -> i32 {
    let h = hnd!(h, -6);
    let p = arg!(path, h, -6);
    match h.fm.dir_size(p) {
        Ok(n) => {
            if !out.is_null() {
                *out = n;
            }
            code_out(h, Ok(()))
        }
        Err(e) => code_out(h, Err(e)),
    }
}

#[no_mangle]
pub unsafe extern "C" fn saar_fm_search(
    h: *mut FmHandle,
    root: *const c_char,
    query: *const c_char,
    max: u32,
) -> *mut c_char {
    let h = hnd!(h, null_mut());
    let r_ = arg!(root, h, null_mut());
    let q = arg!(query, h, null_mut());
    let r = h.fm.search(r_, q, max as usize).map(|v| json::paths(&v));
    str_out(h, r)
}

// ---------- create / modify ----------

#[no_mangle]
pub unsafe extern "C" fn saar_fm_mkdir(h: *mut FmHandle, path: *const c_char, parents: i32) -> *mut c_char {
    let h = hnd!(h, null_mut());
    let p = arg!(path, h, null_mut());
    let r = if parents != 0 { h.fm.mkdir_p(p) } else { h.fm.mkdir(p) };
    str_out(h, r)
}

#[no_mangle]
pub unsafe extern "C" fn saar_fm_create_file(h: *mut FmHandle, path: *const c_char) -> *mut c_char {
    let h = hnd!(h, null_mut());
    let p = arg!(path, h, null_mut());
    let r = h.fm.create_file(p);
    str_out(h, r)
}

#[no_mangle]
pub unsafe extern "C" fn saar_fm_rename(h: *mut FmHandle, path: *const c_char, new_name: *const c_char) -> *mut c_char {
    let h = hnd!(h, null_mut());
    let p = arg!(path, h, null_mut());
    let n = arg!(new_name, h, null_mut());
    let r = h.fm.rename(p, n);
    str_out(h, r)
}

#[no_mangle]
pub unsafe extern "C" fn saar_fm_copy(h: *mut FmHandle, src: *const c_char, dst_dir: *const c_char) -> *mut c_char {
    let h = hnd!(h, null_mut());
    let s = arg!(src, h, null_mut());
    let d = arg!(dst_dir, h, null_mut());
    let r = h.fm.copy(s, d);
    str_out(h, r)
}

#[no_mangle]
pub unsafe extern "C" fn saar_fm_move(h: *mut FmHandle, src: *const c_char, dst_dir: *const c_char) -> *mut c_char {
    let h = hnd!(h, null_mut());
    let s = arg!(src, h, null_mut());
    let d = arg!(dst_dir, h, null_mut());
    let r = h.fm.move_to(s, d);
    str_out(h, r)
}

/// Permanent delete (recursive).
#[no_mangle]
pub unsafe extern "C" fn saar_fm_delete(h: *mut FmHandle, path: *const c_char) -> i32 {
    let h = hnd!(h, -6);
    let p = arg!(path, h, -6);
    let r = h.fm.delete(p);
    code_out(h, r)
}

// ---------- trash ----------

/// Returns trash id (>0) or -code.
#[no_mangle]
pub unsafe extern "C" fn saar_fm_trash(h: *mut FmHandle, path: *const c_char) -> i64 {
    let h = hnd!(h, -6);
    let p = arg!(path, h, -6);
    match h.fm.trash(p) {
        Ok(id) => {
            h.last_err = 0;
            id as i64
        }
        Err(e) => {
            h.last_err = e.code();
            -(e.code() as i64)
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn saar_fm_trash_list(h: *mut FmHandle) -> *mut c_char {
    let h = hnd!(h, null_mut());
    let s = json::trash(h.fm.trash_items());
    str_out(h, Ok(s))
}

#[no_mangle]
pub unsafe extern "C" fn saar_fm_restore(h: *mut FmHandle, id: u64) -> *mut c_char {
    let h = hnd!(h, null_mut());
    let r = h.fm.restore(id);
    str_out(h, r)
}

#[no_mangle]
pub unsafe extern "C" fn saar_fm_purge(h: *mut FmHandle, id: u64) -> i32 {
    let h = hnd!(h, -6);
    let r = h.fm.purge(id);
    code_out(h, r)
}

#[no_mangle]
pub unsafe extern "C" fn saar_fm_empty_trash(h: *mut FmHandle) -> i32 {
    let h = hnd!(h, -6);
    let r = h.fm.empty_trash();
    code_out(h, r)
}

// ---------- clipboard ----------

/// `paths` = newline-separated list. cut != 0 -> move on paste.
#[no_mangle]
pub unsafe extern "C" fn saar_fm_clip_set(h: *mut FmHandle, paths: *const c_char, cut: i32) -> i32 {
    let h = hnd!(h, -6);
    let s = arg!(paths, h, -6);
    let v: Vec<String> = s.lines().filter(|l| !l.is_empty()).map(String::from).collect();
    h.fm.clipboard_set(&v, cut != 0);
    code_out(h, Ok(()))
}

#[no_mangle]
pub unsafe extern "C" fn saar_fm_clip_len(h: *mut FmHandle) -> i32 {
    let h = hnd!(h, 0);
    h.fm.clipboard_len() as i32
}

/// Returns JSON array of new paths.
#[no_mangle]
pub unsafe extern "C" fn saar_fm_paste(h: *mut FmHandle, dst_dir: *const c_char) -> *mut c_char {
    let h = hnd!(h, null_mut());
    let d = arg!(dst_dir, h, null_mut());
    let r = h.fm.paste(d).map(|v| json::paths(&v));
    str_out(h, r)
}

// ---------- file contents ----------

/// Reads a file into `buf`. *len always receives the file size. If cap is too
/// small nothing is copied and -9 (TooBig) is returned.
#[no_mangle]
pub unsafe extern "C" fn saar_fm_read(
    h: *mut FmHandle,
    path: *const c_char,
    buf: *mut u8,
    cap: usize,
    len: *mut usize,
) -> i32 {
    let h = hnd!(h, -6);
    let p = arg!(path, h, -6);
    match h.fm.read(p) {
        Ok(data) => {
            if !len.is_null() {
                *len = data.len();
            }
            if data.len() > cap || (buf.is_null() && !data.is_empty()) {
                return code_out(h, Err(FsError::TooBig));
            }
            if !data.is_empty() {
                core::ptr::copy_nonoverlapping(data.as_ptr(), buf, data.len());
            }
            code_out(h, Ok(()))
        }
        Err(e) => code_out(h, Err(e)),
    }
}

#[no_mangle]
pub unsafe extern "C" fn saar_fm_write(h: *mut FmHandle, path: *const c_char, data: *const u8, len: usize) -> i32 {
    let h = hnd!(h, -6);
    let p = arg!(path, h, -6);
    let slice: &[u8] = if len == 0 { &[] } else if data.is_null() { return code_out(h, Err(FsError::Invalid)) } else { core::slice::from_raw_parts(data, len) };
    let r = h.fm.write(p, slice);
    code_out(h, r)
}
