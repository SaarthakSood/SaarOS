//! SaarOS calculator backend: expression engine (scientific + programmer ops),
//! variables, memory, history, angle modes and a C ABI. `no_std + alloc` capable.
#![cfg_attr(not(feature = "std"), no_std)]
extern crate alloc;

pub mod calc;
pub mod error;
pub mod eval;
pub mod ffi;
pub mod fmt;
pub mod lexer;

pub use calc::{AngleMode, Calc, HistItem};
pub use error::CalcError;
pub use fmt::{format_number, to_base};
