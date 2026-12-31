//! SaarOS file manager backend.
//!
//! * `no_std + alloc` capable (disable the default `std` feature for the kernel).
//! * Storage is abstracted by the [`vfs::Backend`] trait:
//!   - [`memfs::MemFs`]    in-memory FS (ramfs / tests)
//!   - [`hostfs::HostFs`]  sandboxed host directory (needs `std`)
//!   - [`cbackend::CBackend`] bridges to the C kernel VFS via callbacks
//! * [`manager::FileManager`] is the actual file manager logic.
//! * [`ffi`] exposes everything over a C ABI (JSON strings for lists).
#![cfg_attr(not(feature = "std"), no_std)]
extern crate alloc;

pub mod cbackend;
pub mod ffi;
pub mod json;
pub mod manager;
pub mod memfs;
pub mod path;
pub mod vfs;
#[cfg(feature = "std")]
pub mod hostfs;

pub use manager::{FileManager, ListOptions, SortKey, TrashItem};
pub use memfs::MemFs;
pub use vfs::{Backend, Entry, FsError, Kind, Meta};
