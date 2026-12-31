use alloc::{string::String, vec::Vec};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Kind {
    File,
    Dir,
}

#[derive(Clone, Copy, Debug)]
pub struct Meta {
    pub kind: Kind,
    pub size: u64,
    /// Seconds (unix time on host, tick counter in MemFs).
    pub modified: u64,
}

#[derive(Clone, Debug)]
pub struct Entry {
    pub name: String,
    pub meta: Meta,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(i32)]
pub enum FsError {
    NotFound = 1,
    Exists = 2,
    NotDir = 3,
    IsDir = 4,
    NotEmpty = 5,
    Invalid = 6,
    Denied = 7,
    Io = 8,
    TooBig = 9,
}

impl FsError {
    pub fn code(self) -> i32 {
        self as i32
    }
    pub fn from_code(c: i32) -> FsError {
        match c {
            1 => FsError::NotFound,
            2 => FsError::Exists,
            3 => FsError::NotDir,
            4 => FsError::IsDir,
            5 => FsError::NotEmpty,
            6 => FsError::Invalid,
            7 => FsError::Denied,
            9 => FsError::TooBig,
            _ => FsError::Io,
        }
    }
    pub fn message(self) -> &'static str {
        match self {
            FsError::NotFound => "not found",
            FsError::Exists => "already exists",
            FsError::NotDir => "not a directory",
            FsError::IsDir => "is a directory",
            FsError::NotEmpty => "directory not empty",
            FsError::Invalid => "invalid argument",
            FsError::Denied => "permission denied",
            FsError::Io => "i/o error",
            FsError::TooBig => "buffer too small",
        }
    }
}

pub type Result<T> = core::result::Result<T, FsError>;

/// Storage abstraction. All paths are absolute and already normalized
/// (`/a/b`, no `.`/`..`, no trailing slash except root `/`).
pub trait Backend {
    fn stat(&self, path: &str) -> Result<Meta>;
    fn read_dir(&self, path: &str) -> Result<Vec<Entry>>;
    fn read_file(&self, path: &str) -> Result<Vec<u8>>;
    /// Create or overwrite a file. Parent must exist.
    fn write_file(&mut self, path: &str, data: &[u8]) -> Result<()>;
    fn create_dir(&mut self, path: &str) -> Result<()>;
    fn remove_file(&mut self, path: &str) -> Result<()>;
    /// Must fail with `NotEmpty` if the directory has children.
    fn remove_dir(&mut self, path: &str) -> Result<()>;
    /// Must fail with `Exists` if `to` exists. Works for files and dirs.
    fn rename(&mut self, from: &str, to: &str) -> Result<()>;
}
