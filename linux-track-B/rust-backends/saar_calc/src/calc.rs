use crate::error::{CalcError, Result};
use crate::eval::{is_reserved, Ctx, Parser};
use crate::fmt::format_number;
use crate::lexer::{lex, Tok};
use alloc::{collections::BTreeMap, string::String, vec::Vec};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum AngleMode {
    Deg,
    Rad,
    Grad,
}

impl AngleMode {
    pub fn from_i32(v: i32) -> AngleMode {
        match v {
            1 => AngleMode::Rad,
            2 => AngleMode::Grad,
            _ => AngleMode::Deg,
        }
    }
}

#[derive(Clone, Debug)]
pub struct HistItem {
    pub expr: String,
    pub result: f64,
}

pub struct Calc {
    pub angle: AngleMode,
    vars: BTreeMap<String, f64>,
    mem: f64,
    ans: f64,
    hist: Vec<HistItem>,
    hist_cap: usize,
}

impl Default for Calc {
    fn default() -> Self {
        Self::new()
    }
}

impl Calc {
    pub fn new() -> Self {
        Calc { angle: AngleMode::Deg, vars: BTreeMap::new(), mem: 0.0, ans: 0.0, hist: Vec::new(), hist_cap: 200 }
    }

    /// Evaluate an expression. `name = expr` assigns a variable.
    pub fn eval(&mut self, src: &str) -> Result<f64> {
        let toks = lex(src)?;
        if toks.is_empty() {
            return Err(CalcError::Syntax(0));
        }
        let (assign, body) = match (&toks[0].0, toks.get(1).map(|t| &t.0)) {
            (Tok::Ident(n), Some(Tok::Assign)) => {
                if is_reserved(n) {
                    return Err(CalcError::Reserved(n.clone()));
                }
                (Some(n.clone()), &toks[2..])
            }
            _ => (None, &toks[..]),
        };
        let v = {
            let cx = Ctx { angle: self.angle, vars: &self.vars, ans: self.ans, mem: self.mem };
            Parser::new(body, src.len(), &cx).parse_all()?
        };
        if let Some(n) = assign {
            self.vars.insert(n, v);
        }
        self.ans = v;
        if self.hist.len() >= self.hist_cap {
            self.hist.remove(0);
        }
        self.hist.push(HistItem { expr: String::from(src.trim()), result: v });
        Ok(v)
    }

    /// Evaluate and format for display.
    pub fn eval_str(&mut self, src: &str) -> Result<String> {
        self.eval(src).map(format_number)
    }

    pub fn ans(&self) -> f64 {
        self.ans
    }
    pub fn history(&self) -> &[HistItem] {
        &self.hist
    }
    pub fn clear_history(&mut self) {
        self.hist.clear();
    }
    pub fn var(&self, name: &str) -> Option<f64> {
        self.vars.get(name).copied()
    }
    pub fn clear_vars(&mut self) {
        self.vars.clear();
    }

    // memory keys
    pub fn mem_clear(&mut self) {
        self.mem = 0.0;
    }
    pub fn mem_add(&mut self, v: f64) {
        self.mem += v;
    }
    pub fn mem_sub(&mut self, v: f64) {
        self.mem -= v;
    }
    pub fn mem_recall(&self) -> f64 {
        self.mem
    }
}
