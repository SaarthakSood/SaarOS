//! Recursive-descent evaluator (evaluates while parsing, no AST).
//!
//! Precedence (low -> high):
//!   |  <  xor  <  &  <  << >>  <  + -  <  * / mod (+ implicit *)  <  unary - + ~  <  ^ (right)  <  postfix ! %
use crate::calc::AngleMode;
use crate::error::{CalcError, Result};
use crate::lexer::{Tok, Token};
use alloc::{collections::BTreeMap, string::String, vec::Vec};
use core::f64::consts::{E, PI, TAU};

pub struct Ctx<'a> {
    pub angle: AngleMode,
    pub vars: &'a BTreeMap<String, f64>,
    pub ans: f64,
    pub mem: f64,
}

pub struct Parser<'a> {
    t: &'a [Token],
    i: usize,
    end: usize,
    cx: &'a Ctx<'a>,
}

fn chk(x: f64) -> Result<f64> {
    if x.is_nan() {
        Err(CalcError::Domain)
    } else if x.is_infinite() {
        Err(CalcError::Overflow)
    } else {
        Ok(x)
    }
}

fn to_i64(x: f64) -> Result<i64> {
    if !x.is_finite() || x != libm::trunc(x) || libm::fabs(x) >= 9.223372036854776e18 {
        return Err(CalcError::Domain);
    }
    Ok(x as i64)
}

fn is_int(x: f64) -> bool {
    x.is_finite() && x == libm::trunc(x)
}

pub fn factorial(x: f64) -> Result<f64> {
    if !is_int(x) || x < 0.0 || x > 170.0 {
        return Err(CalcError::Domain);
    }
    let mut r = 1.0;
    let mut k = 2.0;
    while k <= x {
        r *= k;
        k += 1.0;
    }
    Ok(r)
}

impl<'a> Parser<'a> {
    /// `src_len` is only used for the "unexpected end" error position.
    pub fn new(t: &'a [Token], src_len: usize, cx: &'a Ctx<'a>) -> Self {
        Parser { t, i: 0, end: src_len, cx }
    }

    pub fn parse_all(&mut self) -> Result<f64> {
        let v = self.or()?;
        if self.i < self.t.len() {
            return Err(CalcError::Syntax(self.t[self.i].1));
        }
        Ok(v)
    }

    fn peek(&self) -> Option<&Tok> {
        self.t.get(self.i).map(|x| &x.0)
    }
    fn pos(&self) -> usize {
        self.t.get(self.i).map_or(self.end, |x| x.1)
    }
    fn eat(&mut self, want: &Tok) -> bool {
        if self.peek() == Some(want) {
            self.i += 1;
            true
        } else {
            false
        }
    }

    fn or(&mut self) -> Result<f64> {
        let mut l = self.xor()?;
        while self.eat(&Tok::Pipe) {
            let r = self.xor()?;
            l = (to_i64(l)? | to_i64(r)?) as f64;
        }
        Ok(l)
    }
    fn xor(&mut self) -> Result<f64> {
        let mut l = self.and()?;
        while self.eat(&Tok::Xor) {
            let r = self.and()?;
            l = (to_i64(l)? ^ to_i64(r)?) as f64;
        }
        Ok(l)
    }
    fn and(&mut self) -> Result<f64> {
        let mut l = self.shift()?;
        while self.eat(&Tok::Amp) {
            let r = self.shift()?;
            l = (to_i64(l)? & to_i64(r)?) as f64;
        }
        Ok(l)
    }
    fn shift(&mut self) -> Result<f64> {
        let mut l = self.add()?;
        loop {
            let left = match self.peek() {
                Some(Tok::Shl) => true,
                Some(Tok::Shr) => false,
                _ => return Ok(l),
            };
            self.i += 1;
            let r = to_i64(self.add()?)?;
            if !(0..64).contains(&r) {
                return Err(CalcError::Domain);
            }
            let a = to_i64(l)?;
            l = if left { a.checked_shl(r as u32).ok_or(CalcError::Overflow)? } else { a >> r } as f64;
        }
    }
    fn add(&mut self) -> Result<f64> {
        let mut l = self.mul()?;
        loop {
            match self.peek() {
                Some(Tok::Plus) => {
                    self.i += 1;
                    l = chk(l + self.mul()?)?;
                }
                Some(Tok::Minus) => {
                    self.i += 1;
                    l = chk(l - self.mul()?)?;
                }
                _ => return Ok(l),
            }
        }
    }
    fn mul(&mut self) -> Result<f64> {
        let mut l = self.unary()?;
        loop {
            match self.peek() {
                Some(Tok::Star) => {
                    self.i += 1;
                    l = chk(l * self.unary()?)?;
                }
                Some(Tok::Slash) => {
                    self.i += 1;
                    let r = self.unary()?;
                    if r == 0.0 {
                        return Err(CalcError::DivZero);
                    }
                    l = chk(l / r)?;
                }
                Some(Tok::Mod) => {
                    self.i += 1;
                    let r = self.unary()?;
                    if r == 0.0 {
                        return Err(CalcError::DivZero);
                    }
                    // floored modulo (result takes the sign of the divisor)
                    l = chk(l - r * libm::floor(l / r))?;
                }
                // implicit multiplication: 2pi, 3(4+1), 2sin(30)
                Some(Tok::LParen) | Some(Tok::Ident(_)) => {
                    l = chk(l * self.unary()?)?;
                }
                _ => return Ok(l),
            }
        }
    }
    fn unary(&mut self) -> Result<f64> {
        match self.peek() {
            Some(Tok::Minus) => {
                self.i += 1;
                Ok(-self.unary()?)
            }
            Some(Tok::Plus) => {
                self.i += 1;
                self.unary()
            }
            Some(Tok::Tilde) => {
                self.i += 1;
                Ok(!to_i64(self.unary()?)? as f64)
            }
            _ => self.pow(),
        }
    }
    fn pow(&mut self) -> Result<f64> {
        let base = self.postfix()?;
        if self.eat(&Tok::Caret) {
            let e = self.unary()?; // right-assoc, allows 2^-3
            if base == 0.0 && e < 0.0 {
                return Err(CalcError::DivZero);
            }
            if base < 0.0 && !is_int(e) {
                return Err(CalcError::Domain);
            }
            return chk(libm::pow(base, e));
        }
        Ok(base)
    }
    fn postfix(&mut self) -> Result<f64> {
        let mut v = self.primary()?;
        loop {
            match self.peek() {
                Some(Tok::Bang) => {
                    self.i += 1;
                    v = factorial(v)?;
                }
                Some(Tok::Percent) => {
                    self.i += 1;
                    v /= 100.0;
                }
                _ => return Ok(v),
            }
        }
    }
    fn primary(&mut self) -> Result<f64> {
        let pos = self.pos();
        match self.t.get(self.i).map(|x| x.0.clone()) {
            Some(Tok::Num(v)) => {
                self.i += 1;
                Ok(v)
            }
            Some(Tok::LParen) => {
                self.i += 1;
                let v = self.or()?;
                if !self.eat(&Tok::RParen) {
                    return Err(CalcError::Syntax(self.pos()));
                }
                Ok(v)
            }
            Some(Tok::Ident(name)) => {
                self.i += 1;
                if self.peek() == Some(&Tok::LParen) {
                    self.i += 1;
                    let mut args = Vec::new();
                    if !self.eat(&Tok::RParen) {
                        loop {
                            args.push(self.or()?);
                            if self.eat(&Tok::Comma) {
                                continue;
                            }
                            if self.eat(&Tok::RParen) {
                                break;
                            }
                            return Err(CalcError::Syntax(self.pos()));
                        }
                    }
                    call(&name, &args, self.cx.angle)
                } else {
                    self.constant(&name)
                }
            }
            _ => Err(CalcError::Syntax(pos)),
        }
    }
    fn constant(&self, name: &str) -> Result<f64> {
        if let Some(v) = self.cx.vars.get(name) {
            return Ok(*v);
        }
        match name.to_lowercase().as_str() {
            "pi" => Ok(PI),
            "e" => Ok(E),
            "tau" => Ok(TAU),
            "phi" => Ok(1.618033988749895),
            "ans" => Ok(self.cx.ans),
            "mr" => Ok(self.cx.mem),
            _ => Err(CalcError::UnknownIdent(String::from(name))),
        }
    }
}

pub fn is_reserved(name: &str) -> bool {
    matches!(name.to_lowercase().as_str(), "pi" | "e" | "tau" | "phi" | "ans" | "mr")
        || FUNCS.contains(&name.to_lowercase().as_str())
}

const FUNCS: &[&str] = &[
    "sin", "cos", "tan", "asin", "acos", "atan", "sinh", "cosh", "tanh", "asinh", "acosh", "atanh", "sqrt",
    "cbrt", "ln", "log", "log10", "log2", "exp", "abs", "floor", "ceil", "round", "trunc", "frac", "fact",
    "sign", "deg", "rad", "pow", "atan2", "hypot", "root", "ncr", "npr", "gcd", "lcm", "min", "max", "sum",
    "avg", "mod",
];

fn to_rad(x: f64, m: AngleMode) -> f64 {
    match m {
        AngleMode::Rad => x,
        AngleMode::Deg => x * PI / 180.0,
        AngleMode::Grad => x * PI / 200.0,
    }
}
fn from_rad(x: f64, m: AngleMode) -> f64 {
    match m {
        AngleMode::Rad => x,
        AngleMode::Deg => x * 180.0 / PI,
        AngleMode::Grad => x * 200.0 / PI,
    }
}
/// Kill float dust like sin(180deg) = 1.2e-16.
fn clean(x: f64) -> f64 {
    if libm::fabs(x) < 1e-14 { 0.0 } else { x }
}

fn gcd(mut a: i64, mut b: i64) -> i64 {
    a = a.abs();
    b = b.abs();
    while b != 0 {
        let t = a % b;
        a = b;
        b = t;
    }
    a
}

fn call(name: &str, a: &[f64], m: AngleMode) -> Result<f64> {
    let n = name.to_lowercase();
    let n = n.as_str();
    if !FUNCS.contains(&n) {
        return Err(CalcError::UnknownFunc(String::from(name)));
    }
    let bad = || CalcError::Args(String::from(name));
    // variadic
    match n {
        "min" | "max" | "sum" | "avg" => {
            if a.is_empty() {
                return Err(bad());
            }
            let r = match n {
                "min" => a.iter().cloned().fold(f64::INFINITY, f64::min),
                "max" => a.iter().cloned().fold(f64::NEG_INFINITY, f64::max),
                "sum" => a.iter().sum(),
                _ => a.iter().sum::<f64>() / a.len() as f64,
            };
            return chk(r);
        }
        "log" if a.len() == 2 => {
            if a[0] <= 0.0 || a[1] <= 0.0 || a[1] == 1.0 {
                return Err(CalcError::Domain);
            }
            return chk(libm::log(a[0]) / libm::log(a[1]));
        }
        _ => {}
    }
    let two = matches!(n, "pow" | "atan2" | "hypot" | "root" | "ncr" | "npr" | "gcd" | "lcm" | "mod");
    if a.len() != if two { 2 } else { 1 } {
        return Err(bad());
    }
    let x = a[0];
    let r = match n {
        "sin" => clean(libm::sin(to_rad(x, m))),
        "cos" => clean(libm::cos(to_rad(x, m))),
        "tan" => {
            let r = to_rad(x, m);
            if libm::fabs(libm::cos(r)) < 1e-14 {
                return Err(CalcError::Domain);
            }
            clean(libm::tan(r))
        }
        "asin" | "acos" => {
            if !(-1.0..=1.0).contains(&x) {
                return Err(CalcError::Domain);
            }
            clean(from_rad(if n == "asin" { libm::asin(x) } else { libm::acos(x) }, m))
        }
        "atan" => clean(from_rad(libm::atan(x), m)),
        "atan2" => clean(from_rad(libm::atan2(x, a[1]), m)),
        "sinh" => libm::sinh(x),
        "cosh" => libm::cosh(x),
        "tanh" => libm::tanh(x),
        "asinh" => libm::asinh(x),
        "acosh" => {
            if x < 1.0 {
                return Err(CalcError::Domain);
            }
            libm::acosh(x)
        }
        "atanh" => {
            if libm::fabs(x) >= 1.0 {
                return Err(CalcError::Domain);
            }
            libm::atanh(x)
        }
        "sqrt" => {
            if x < 0.0 {
                return Err(CalcError::Domain);
            }
            libm::sqrt(x)
        }
        "cbrt" => libm::cbrt(x),
        "ln" | "log" | "log10" | "log2" => {
            if x <= 0.0 {
                return Err(CalcError::Domain);
            }
            match n {
                "ln" => libm::log(x),
                "log2" => libm::log2(x),
                _ => libm::log10(x),
            }
        }
        "exp" => libm::exp(x),
        "abs" => libm::fabs(x),
        "floor" => libm::floor(x),
        "ceil" => libm::ceil(x),
        "round" => libm::round(x),
        "trunc" => libm::trunc(x),
        "frac" => x - libm::trunc(x),
        "fact" => factorial(x)?,
        "sign" => {
            if x > 0.0 { 1.0 } else if x < 0.0 { -1.0 } else { 0.0 }
        }
        "deg" => x * 180.0 / PI,
        "rad" => x * PI / 180.0,
        "pow" => {
            if x == 0.0 && a[1] < 0.0 {
                return Err(CalcError::DivZero);
            }
            if x < 0.0 && !is_int(a[1]) {
                return Err(CalcError::Domain);
            }
            libm::pow(x, a[1])
        }
        "hypot" => libm::hypot(x, a[1]),
        "root" => {
            // root(x, n): nth root
            if a[1] == 0.0 {
                return Err(CalcError::DivZero);
            }
            if x < 0.0 {
                if is_int(a[1]) && (a[1] as i64) % 2 != 0 {
                    -libm::pow(-x, 1.0 / a[1])
                } else {
                    return Err(CalcError::Domain);
                }
            } else {
                libm::pow(x, 1.0 / a[1])
            }
        }
        "mod" => {
            if a[1] == 0.0 {
                return Err(CalcError::DivZero);
            }
            x - a[1] * libm::floor(x / a[1])
        }
        "ncr" | "npr" => {
            if !is_int(x) || !is_int(a[1]) || x < 0.0 || a[1] < 0.0 || a[1] > x {
                return Err(CalcError::Domain);
            }
            let (nn, kk) = (x, if n == "ncr" { a[1].min(x - a[1]) } else { a[1] });
            let mut r = 1.0;
            let mut i = 1.0;
            while i <= kk {
                r = if n == "ncr" { r * (nn - kk + i) / i } else { r * (nn - i + 1.0) };
                i += 1.0;
            }
            libm::round(r)
        }
        "gcd" | "lcm" => {
            let (p, q) = (to_i64(x)?, to_i64(a[1])?);
            let g = gcd(p, q);
            if n == "gcd" {
                g as f64
            } else if g == 0 {
                0.0
            } else {
                libm::fabs((p / g) as f64 * q as f64)
            }
        }
        _ => return Err(CalcError::UnknownFunc(String::from(name))),
    };
    chk(r)
}
