use crate::model::*;
use alloc::{boxed::Box, vec::Vec};
use core::ffi::{c_char, CStr};

#[repr(C)]
#[derive(Clone, Copy)]
pub struct TmRaw {
    pub pid: i32,
    pub ppid: i32,
    pub state: i32,
    pub native: u8,
    pub thread: u8,
    pub nthr: u16,
    pub mem_kib: u32,
    pub cpu_ticks: u32,
    pub name: [u8; 32],
}

#[repr(C)]
pub struct TmRow {
    pub pid: i32,
    pub ppid: i32,
    pub cpu_x10: u32,
    pub mem_kib: u32,
    pub state: i32,
    pub native: u8,
    pub thread: u8,
    pub nthr: u16,
    pub name: [u8; 32],
    pub state_str: [u8; 12],
}

#[repr(C)]
pub struct TmSummary {
    pub procs: u32,
    pub running: u32,
    pub runnable: u32,
    pub blocked: u32,
    pub sleeping: u32,
    pub zombies: u32,
    pub total_cpu_x10: u32,
    pub total_mem_kib: u64,
}

pub struct TmHandle {
    tm: Tm,
}

fn state_str_bytes(state: i32) -> &'static [u8] {
    match state {
        0 => b"Free",
        1 => b"Runnable",
        2 => b"Running",
        3 => b"Blocked",
        4 => b"Sleeping",
        5 => b"Zombie",
        _ => b"?",
    }
}

fn fill_state_str(state: i32, out: &mut [u8; 12]) {
    let src = state_str_bytes(state);
    let mut i = 0;
    while i < src.len() && i < 12 {
        out[i] = src[i];
        i += 1;
    }
}

/// # Safety
/// Returns an owned handle; free it with `saar_tm_free`.
#[no_mangle]
pub unsafe extern "C" fn saar_tm_new() -> *mut TmHandle {
    Box::into_raw(Box::new(TmHandle { tm: Tm::new() }))
}

/// # Safety
/// `h` must be null or come from `saar_tm_new` and not be used afterwards.
#[no_mangle]
pub unsafe extern "C" fn saar_tm_free(h: *mut TmHandle) {
    if h.is_null() {
        return;
    }
    drop(Box::from_raw(h));
}

/// # Safety
/// `h` valid handle; `raw` null or `n` readable `TmRaw`.
#[no_mangle]
pub unsafe extern "C" fn saar_tm_update(h: *mut TmHandle, raw: *const TmRaw, n: usize, now_ticks: u32) -> i32 {
    if h.is_null() {
        return -1;
    }
    if n == 0 {
        let tm = &mut (*h).tm;
        tm.update(&[], now_ticks);
        return 0;
    }
    if raw.is_null() {
        return -1;
    }
    let n = n.min(4096);
    let slice = core::slice::from_raw_parts(raw, n);
    let mut v: Vec<Raw> = Vec::with_capacity(n);
    let mut i = 0;
    while i < n {
        let r = &slice[i];
        v.push(Raw {
            pid: r.pid,
            ppid: r.ppid,
            state: r.state,
            native: r.native,
            thread: r.thread,
            nthr: r.nthr,
            mem_kib: r.mem_kib,
            cpu_ticks: r.cpu_ticks,
            name: r.name,
        });
        i += 1;
    }
    let tm = &mut (*h).tm;
    tm.update(&v, now_ticks);
    0
}

/// # Safety
/// `h` valid handle.
#[no_mangle]
pub unsafe extern "C" fn saar_tm_set_sort(h: *mut TmHandle, key: i32, desc: i32) -> i32 {
    if h.is_null() {
        return -1;
    }
    let tm = &mut (*h).tm;
    if !tm.set_sort(key, desc != 0) {
        return -5;
    }
    0
}

/// # Safety
/// `h` valid handle; `f` null or NUL-terminated.
#[no_mangle]
pub unsafe extern "C" fn saar_tm_set_filter(h: *mut TmHandle, f: *const c_char) -> i32 {
    if h.is_null() {
        return -1;
    }
    let tm = &mut (*h).tm;
    if f.is_null() {
        tm.set_filter("");
        return 0;
    }
    let s = match CStr::from_ptr(f).to_str() {
        Ok(s) => s,
        Err(_) => return -5,
    };
    tm.set_filter(s);
    0
}

/// # Safety
/// `h` valid handle.
#[no_mangle]
pub unsafe extern "C" fn saar_tm_count(h: *mut TmHandle) -> i32 {
    if h.is_null() {
        return -1;
    }
    let tm = &(*h).tm;
    tm.count() as i32
}

/// # Safety
/// `h` valid handle; `out` writable.
#[no_mangle]
pub unsafe extern "C" fn saar_tm_row(h: *mut TmHandle, idx: u32, out: *mut TmRow) -> i32 {
    if h.is_null() || out.is_null() {
        return -1;
    }
    let tm = &(*h).tm;
    let row = match tm.row(idx as usize) {
        Some(r) => r,
        None => return -2,
    };
    let mut sstr = [0u8; 12];
    fill_state_str(row.state, &mut sstr);
    let out_row = TmRow {
        pid: row.pid,
        ppid: row.ppid,
        cpu_x10: row.cpu_x10,
        mem_kib: row.mem_kib,
        state: row.state,
        native: row.native,
        thread: row.thread,
        nthr: row.nthr,
        name: row.name,
        state_str: sstr,
    };
    core::ptr::write(out, out_row);
    0
}

/// # Safety
/// `h` valid handle; `out` writable.
#[no_mangle]
pub unsafe extern "C" fn saar_tm_summary(h: *mut TmHandle, out: *mut TmSummary) -> i32 {
    if h.is_null() || out.is_null() {
        return -1;
    }
    let tm = &(*h).tm;
    let s = tm.summary();
    let out_summary = TmSummary {
        procs: s.procs,
        running: s.running,
        runnable: s.runnable,
        blocked: s.blocked,
        sleeping: s.sleeping,
        zombies: s.zombies,
        total_cpu_x10: s.total_cpu_x10,
        total_mem_kib: s.total_mem_kib,
    };
    core::ptr::write(out, out_summary);
    0
}

/// # Safety
/// `h` valid handle.
#[no_mangle]
pub unsafe extern "C" fn saar_tm_set_self(h: *mut TmHandle, pid: i32) -> i32 {
    if h.is_null() {
        return -1;
    }
    let tm = &mut (*h).tm;
    tm.set_self(pid);
    0
}

/// # Safety
/// `h` valid handle.
#[no_mangle]
pub unsafe extern "C" fn saar_tm_can_kill(h: *mut TmHandle, pid: i32) -> i32 {
    if h.is_null() {
        return -1;
    }
    let tm = &(*h).tm;
    match tm.can_kill(pid) {
        Ok(()) => 0,
        Err(c) => -c,
    }
}
