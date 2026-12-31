//! C ABI for the calculator. Error return = `-code` (see `CalcError::code`).
use crate::calc::{AngleMode, Calc};
use crate::fmt::{format_number, to_base};
use alloc::{boxed::Box, ffi::CString, format, string::String};
use core::ffi::{c_char, CStr};
use core::ptr::null_mut;

pub struct CalcHandle {
    calc: Calc,
}

unsafe fn cstr<'a>(p: *const c_char) -> Option<&'a str> {
    if p.is_null() { None } else { CStr::from_ptr(p).to_str().ok() }
}

/// Copy `s` into `out` (truncating) with NUL terminator.
unsafe fn put(out: *mut c_char, cap: usize, s: &str) {
    if out.is_null() || cap == 0 {
        return;
    }
    let n = s.len().min(cap - 1);
    core::ptr::copy_nonoverlapping(s.as_ptr(), out as *mut u8, n);
    *out.add(n) = 0;
}

#[no_mangle]
pub extern "C" fn saar_calc_new() -> *mut CalcHandle {
    Box::into_raw(Box::new(CalcHandle { calc: Calc::new() }))
}

#[no_mangle]
pub unsafe extern "C" fn saar_calc_free(h: *mut CalcHandle) {
    if !h.is_null() {
        drop(Box::from_raw(h));
    }
}

/// Evaluate `expr`; writes the formatted result (or the error message) into `out`.
/// Returns 0 or -code.
#[no_mangle]
pub unsafe extern "C" fn saar_calc_eval(h: *mut CalcHandle, expr: *const c_char, out: *mut c_char, cap: usize) -> i32 {
    let (Some(h), Some(e)) = (h.as_mut(), cstr(expr)) else { return -1 };
    match h.calc.eval_str(e) {
        Ok(s) => {
            put(out, cap, &s);
            0
        }
        Err(err) => {
            put(out, cap, &format!("{}", err));
            -err.code()
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn saar_calc_eval_f64(h: *mut CalcHandle, expr: *const c_char, result: *mut f64) -> i32 {
    let (Some(h), Some(e)) = (h.as_mut(), cstr(expr)) else { return -1 };
    match h.calc.eval(e) {
        Ok(v) => {
            if !result.is_null() {
                *result = v;
            }
            0
        }
        Err(err) => -err.code(),
    }
}

/// 0 = degrees, 1 = radians, 2 = gradians
#[no_mangle]
pub unsafe extern "C" fn saar_calc_set_angle(h: *mut CalcHandle, mode: i32) {
    if let Some(h) = h.as_mut() {
        h.calc.angle = AngleMode::from_i32(mode);
    }
}

/// op: 0 clear, 1 add (M+), 2 subtract (M-), 3 recall. Returns the memory value.
#[no_mangle]
pub unsafe extern "C" fn saar_calc_mem(h: *mut CalcHandle, op: i32, value: f64) -> f64 {
    let Some(h) = h.as_mut() else { return 0.0 };
    match op {
        0 => h.calc.mem_clear(),
        1 => h.calc.mem_add(value),
        2 => h.calc.mem_sub(value),
        _ => {}
    }
    h.calc.mem_recall()
}

/// History as JSON: [{"expr":"2+2","result":"4"}, ...]. Free with saar_calc_free_string.
#[no_mangle]
pub unsafe extern "C" fn saar_calc_history_json(h: *mut CalcHandle) -> *mut c_char {
    let Some(h) = h.as_mut() else { return null_mut() };
    let mut s = String::from("[");
    for (i, it) in h.calc.history().iter().enumerate() {
        if i > 0 {
            s.push(',');
        }
        s.push_str("{\"expr\":\"");
        for c in it.expr.chars() {
            match c {
                '"' => s.push_str("\\\""),
                '\\' => s.push_str("\\\\"),
                c if (c as u32) < 0x20 => {}
                c => s.push(c),
            }
        }
        s.push_str("\",\"result\":\"");
        s.push_str(&format_number(it.result));
        s.push_str("\"}");
    }
    s.push(']');
    CString::new(s).map(|c| c.into_raw()).unwrap_or(null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn saar_calc_clear_history(h: *mut CalcHandle) {
    if let Some(h) = h.as_mut() {
        h.calc.clear_history();
    }
}

#[no_mangle]
pub unsafe extern "C" fn saar_calc_free_string(s: *mut c_char) {
    if !s.is_null() {
        drop(CString::from_raw(s));
    }
}

/// Programmer mode: integer `value` as text in `base` (2..36). 0 or -3 (domain).
#[no_mangle]
pub unsafe extern "C" fn saar_calc_format_base(value: f64, base: u32, out: *mut c_char, cap: usize) -> i32 {
    match to_base(value, base) {
        Ok(s) => {
            put(out, cap, &s);
            0
        }
        Err(e) => -e.code(),
    }
}
