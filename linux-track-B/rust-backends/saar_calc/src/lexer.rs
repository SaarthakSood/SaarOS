use crate::error::{CalcError, Result};
use alloc::{string::String, vec::Vec};

#[derive(Clone, Debug, PartialEq)]
pub enum Tok {
    Num(f64),
    Ident(String),
    Plus,
    Minus,
    Star,
    Slash,
    Caret,
    Percent,
    Bang,
    LParen,
    RParen,
    Comma,
    Amp,
    Pipe,
    Tilde,
    Xor,
    Mod,
    Shl,
    Shr,
    Assign,
}

pub type Token = (Tok, usize);

pub fn lex(src: &str) -> Result<Vec<Token>> {
    let chars: Vec<(usize, char)> = src.char_indices().collect();
    let mut out = Vec::new();
    let mut i = 0;
    while i < chars.len() {
        let (pos, c) = chars[i];
        match c {
            c if c.is_whitespace() => {
                i += 1;
            }
            '0'..='9' | '.' => {
                let (tok, n) = number(&chars, i, pos)?;
                out.push((tok, pos));
                i += n;
            }
            '+' => {
                out.push((Tok::Plus, pos));
                i += 1;
            }
            '-' | '−' => {
                out.push((Tok::Minus, pos));
                i += 1;
            }
            '*' | '×' | '·' => {
                if c == '*' && chars.get(i + 1).map(|x| x.1) == Some('*') {
                    out.push((Tok::Caret, pos));
                    i += 2;
                } else {
                    out.push((Tok::Star, pos));
                    i += 1;
                }
            }
            '/' | '÷' => {
                out.push((Tok::Slash, pos));
                i += 1;
            }
            '^' => {
                out.push((Tok::Caret, pos));
                i += 1;
            }
            '%' => {
                out.push((Tok::Percent, pos));
                i += 1;
            }
            '!' => {
                out.push((Tok::Bang, pos));
                i += 1;
            }
            '(' => {
                out.push((Tok::LParen, pos));
                i += 1;
            }
            ')' => {
                out.push((Tok::RParen, pos));
                i += 1;
            }
            ',' => {
                out.push((Tok::Comma, pos));
                i += 1;
            }
            '&' => {
                out.push((Tok::Amp, pos));
                i += 1;
            }
            '|' => {
                out.push((Tok::Pipe, pos));
                i += 1;
            }
            '~' => {
                out.push((Tok::Tilde, pos));
                i += 1;
            }
            '=' => {
                out.push((Tok::Assign, pos));
                i += 1;
            }
            '<' if chars.get(i + 1).map(|x| x.1) == Some('<') => {
                out.push((Tok::Shl, pos));
                i += 2;
            }
            '>' if chars.get(i + 1).map(|x| x.1) == Some('>') => {
                out.push((Tok::Shr, pos));
                i += 2;
            }
            'π' => {
                out.push((Tok::Ident(String::from("pi")), pos));
                i += 1;
            }
            '√' => {
                out.push((Tok::Ident(String::from("sqrt")), pos));
                i += 1;
            }
            c if c.is_alphabetic() || c == '_' => {
                let mut s = String::new();
                while i < chars.len() && (chars[i].1.is_alphanumeric() || chars[i].1 == '_') {
                    s.push(chars[i].1);
                    i += 1;
                }
                let t = match s.to_lowercase().as_str() {
                    "and" => Tok::Amp,
                    "or" => Tok::Pipe,
                    "xor" => Tok::Xor,
                    "not" => Tok::Tilde,
                    "mod" => Tok::Mod,
                    _ => Tok::Ident(s),
                };
                out.push((t, pos));
            }
            _ => return Err(CalcError::Syntax(pos)),
        }
    }
    Ok(out)
}

fn number(chars: &[(usize, char)], start: usize, pos: usize) -> Result<(Tok, usize)> {
    let at = |k: usize| chars.get(k).map(|x| x.1);
    // 0x / 0b / 0o literals
    if at(start) == Some('0') {
        let radix = match at(start + 1) {
            Some('x') | Some('X') => 16,
            Some('b') | Some('B') => 2,
            Some('o') | Some('O') => 8,
            _ => 0,
        };
        if radix != 0 {
            let mut j = start + 2;
            let mut v: u64 = 0;
            let mut any = false;
            while let Some(d) = at(j) {
                if d == '_' {
                    j += 1;
                    continue;
                }
                match d.to_digit(radix) {
                    Some(x) => {
                        v = v.checked_mul(radix as u64).and_then(|v| v.checked_add(x as u64)).ok_or(CalcError::Overflow)?;
                        any = true;
                        j += 1;
                    }
                    None => break,
                }
            }
            if !any {
                return Err(CalcError::Syntax(pos));
            }
            return Ok((Tok::Num(v as f64), j - start));
        }
    }
    let mut s = String::new();
    let mut j = start;
    let mut dot = false;
    while let Some(d) = at(j) {
        if d.is_ascii_digit() {
            s.push(d);
        } else if d == '.' && !dot {
            dot = true;
            s.push(d);
        } else if d == '_' {
        } else {
            break;
        }
        j += 1;
    }
    // exponent only if followed by digit or sign+digit
    if matches!(at(j), Some('e') | Some('E')) {
        let sign = matches!(at(j + 1), Some('+') | Some('-'));
        let dig = at(j + 1 + sign as usize).map_or(false, |c| c.is_ascii_digit());
        if dig {
            s.push('e');
            j += 1;
            if sign {
                s.push(at(j).unwrap());
                j += 1;
            }
            while let Some(d) = at(j).filter(|c| c.is_ascii_digit()) {
                s.push(d);
                j += 1;
            }
        }
    }
    let v: f64 = s.parse().map_err(|_| CalcError::Syntax(pos))?;
    Ok((Tok::Num(v), j - start))
}
