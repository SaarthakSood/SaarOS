//! Sandboxed host-directory backend (std only). Everything is confined to `root`;
//! symlinks and `..` can never escape it.
use crate::vfs::*;
use std::fs;
use std::path::{Path, PathBuf};
use std::time::UNIX_EPOCH;

pub struct HostFs {
    root: PathBuf,
}

fn map_err(e: std::io::Error) -> FsError {
    use std::io::ErrorKind::*;
    match e.kind() {
        NotFound => FsError::NotFound,
        AlreadyExists => FsError::Exists,
        PermissionDenied => FsError::Denied,
        InvalidInput | InvalidData => FsError::Invalid,
        _ => FsError::Io,
    }
}

fn meta_of(m: &fs::Metadata) -> Meta {
    Meta {
        kind: if m.is_dir() { Kind::Dir } else { Kind::File },
        size: if m.is_dir() { 0 } else { m.len() },
        modified: m
            .modified()
            .ok()
            .and_then(|t| t.duration_since(UNIX_EPOCH).ok())
            .map(|d| d.as_secs())
            .unwrap_or(0),
    }
}

impl HostFs {
    pub fn new<P: AsRef<Path>>(root: P) -> Result<Self> {
        let root = fs::canonicalize(root).map_err(map_err)?;
        if !root.is_dir() {
            return Err(FsError::NotDir);
        }
        Ok(HostFs { root })
    }

    fn map(&self, p: &str) -> Result<PathBuf> {
        let rel = p.trim_start_matches('/');
        if rel.is_empty() {
            return Ok(self.root.clone());
        }
        let full = self.root.join(rel);
        let parent = full.parent().ok_or(FsError::Invalid)?;
        let cp = parent.canonicalize().map_err(map_err)?;
        if !cp.starts_with(&self.root) {
            return Err(FsError::Denied);
        }
        if let Ok(m) = fs::symlink_metadata(&full) {
            if m.file_type().is_symlink() {
                return Err(FsError::Denied);
            }
        }
        Ok(full)
    }
}

impl Backend for HostFs {
    fn stat(&self, p: &str) -> Result<Meta> {
        let m = fs::metadata(self.map(p)?).map_err(map_err)?;
        Ok(meta_of(&m))
    }

    fn read_dir(&self, p: &str) -> Result<Vec<Entry>> {
        let full = self.map(p)?;
        if !full.is_dir() {
            return Err(if full.exists() { FsError::NotDir } else { FsError::NotFound });
        }
        let mut out = Vec::new();
        for e in fs::read_dir(full).map_err(map_err)? {
            let e = e.map_err(map_err)?;
            // symlinks are not followed or listed
            let m = match e.metadata() {
                Ok(m) if !m.file_type().is_symlink() => m,
                _ => continue,
            };
            out.push(Entry { name: e.file_name().to_string_lossy().into_owned(), meta: meta_of(&m) });
        }
        Ok(out)
    }

    fn read_file(&self, p: &str) -> Result<Vec<u8>> {
        let full = self.map(p)?;
        if full.is_dir() {
            return Err(FsError::IsDir);
        }
        fs::read(full).map_err(map_err)
    }

    fn write_file(&mut self, p: &str, data: &[u8]) -> Result<()> {
        let full = self.map(p)?;
        if full.is_dir() {
            return Err(FsError::IsDir);
        }
        fs::write(full, data).map_err(map_err)
    }

    fn create_dir(&mut self, p: &str) -> Result<()> {
        fs::create_dir(self.map(p)?).map_err(map_err)
    }

    fn remove_file(&mut self, p: &str) -> Result<()> {
        let full = self.map(p)?;
        if full.is_dir() {
            return Err(FsError::IsDir);
        }
        fs::remove_file(full).map_err(map_err)
    }

    fn remove_dir(&mut self, p: &str) -> Result<()> {
        let full = self.map(p)?;
        if full == self.root {
            return Err(FsError::Invalid);
        }
        if !full.is_dir() {
            return Err(FsError::NotDir);
        }
        if fs::read_dir(&full).map_err(map_err)?.next().is_some() {
            return Err(FsError::NotEmpty);
        }
        fs::remove_dir(full).map_err(map_err)
    }

    fn rename(&mut self, from: &str, to: &str) -> Result<()> {
        let a = self.map(from)?;
        let b = self.map(to)?;
        if a == self.root || b == self.root {
            return Err(FsError::Invalid);
        }
        if b.exists() {
            return Err(FsError::Exists);
        }
        fs::rename(a, b).map_err(map_err)
    }
}
