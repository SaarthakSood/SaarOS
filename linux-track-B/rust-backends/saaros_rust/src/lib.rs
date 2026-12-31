//! One static library for the C kernel / hosted apps: `libsaaros_rust.a`.
#![cfg_attr(not(feature = "std"), no_std)]

#[cfg(all(feature = "kernel_rt", feature = "std"))]
compile_error!("kernel_rt needs --no-default-features (no std)");

pub use saar_calc;
pub use saar_elf;
pub use saar_fm;
pub use saar_sched;
pub use saar_tm;

#[cfg(feature = "kernel_rt")]
mod rt;
