use crate::error::{CalcError, Result};
use alloc::{format, string::{String, ToString}, vec::Vec};

fn trim_zeros(s: &str) -> String {
    if s.contains('.') {
        s.trim_end_matches('0').trim_end_matches('.').to_string()
    } else {
        s.to_string()
    }
}

/// Display value with ~12 significant digits, no float noise (0.1+0.2 -> "0.3").
pub fn format_number(x: f64) -> String {
    if x.is_nan() {
        return String::from("NaN");
    }
    if x.is_infinite() {
        return String::from(if x > 0.0 { "Infinity" } else { "-Infinity" });
    }
    if x == 0.0 {
        return String::from("0");
    }
    let ax = libm::fabs(x);
    if ax >= 1e15 || ax < 1e-9 {
        let s = format!("{:.11e}", x);
        return match s.split_once('e') {
            Some((m, e)) => format!("{}e{}", trim_zeros(m), e),
            None => s,
        };
    }
    let mag = libm::floor(libm::log10(ax)) as i32;
    let dec = (11 - mag).clamp(0, 15) as usize;
    trim_zeros(&format!("{:.*}", dec, x))
}

/// Integer value in `base` (2..=36). Negative numbers are shown as 64-bit two's complement.
pub fn to_base(x: f64, base: u32) -> Result<String> {
    if !(2..=36).contains(&base) || !x.is_finite() || x != libm::trunc(x) || libm::fabs(x) >= 9.223372036854776e18 {
        return Err(CalcError::Domain);
    }
    let mut v = (x as i64) as u64;
    if v == 0 {
        return Ok(String::from("0"));
    }
    let mut digits: Vec<char> = Vec::new();
    while v > 0 {
        digits.push(core::char::from_digit((v % base as u64) as u32, base).unwrap().to_ascii_uppercase());
        v /= base as u64;
    }
    digits.reverse();
    Ok(digits.into_iter().collect())
}
