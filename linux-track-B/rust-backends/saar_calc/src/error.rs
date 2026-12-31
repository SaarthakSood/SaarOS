use alloc::string::String;
use core::fmt;

#[derive(Clone, Debug, PartialEq)]
pub enum CalcError {
    /// Byte offset of the problem in the input.
    Syntax(usize),
    DivZero,
    Domain,
    Overflow,
    UnknownIdent(String),
    UnknownFunc(String),
    Args(String),
    Reserved(String),
}

impl CalcError {
    pub fn code(&self) -> i32 {
        match self {
            CalcError::Syntax(_) => 1,
            CalcError::DivZero => 2,
            CalcError::Domain => 3,
            CalcError::Overflow => 4,
            CalcError::UnknownIdent(_) => 5,
            CalcError::UnknownFunc(_) => 6,
            CalcError::Args(_) => 7,
            CalcError::Reserved(_) => 8,
        }
    }
}

impl fmt::Display for CalcError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            CalcError::Syntax(p) => write!(f, "Syntax error at {}", p),
            CalcError::DivZero => f.write_str("Cannot divide by zero"),
            CalcError::Domain => f.write_str("Invalid input"),
            CalcError::Overflow => f.write_str("Overflow"),
            CalcError::UnknownIdent(s) => write!(f, "Unknown name '{}'", s),
            CalcError::UnknownFunc(s) => write!(f, "Unknown function '{}'", s),
            CalcError::Args(s) => write!(f, "Wrong arguments for {}", s),
            CalcError::Reserved(s) => write!(f, "'{}' is reserved", s),
        }
    }
}

pub type Result<T> = core::result::Result<T, CalcError>;
