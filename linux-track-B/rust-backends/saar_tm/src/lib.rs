//! SaarOS task manager backend: process model (sort/filter/CPU%) + C ABI. `no_std + alloc` capable.
#![cfg_attr(not(feature = "std"), no_std)]
extern crate alloc;

pub mod ffi;
pub mod model;
#[cfg(test)]
mod tests;
