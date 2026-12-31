use crate::path;
use crate::vfs::*;
use alloc::{collections::BTreeMap, string::String, vec::Vec};

struct Node {
    kind: Kind,
    data: Vec<u8>,
    modified: u64,
}

/// In-memory filesystem. Good for ramfs, tests and as a scratch backend.
pub struct MemFs {
    nodes: BTreeMap<String, Node>,
    clock: u64,
}

impl Default for MemFs {
    fn default() -> Self {
        Self::new()
    }
}

impl MemFs {
    pub fn new() -> Self {
        let mut nodes = BTreeMap::new();
        nodes.insert(
            String::from("/"),
            Node { kind: Kind::Dir, data: Vec::new(), modified: 0 },
        );
        MemFs { nodes, clock: 0 }
    }

    /// Set the clock used for `modified` stamps (e.g. from the RTC).
    pub fn set_clock(&mut self, t: u64) {
        self.clock = t;
    }

    fn tick(&mut self) -> u64 {
        self.clock += 1;
        self.clock
    }

    fn need_dir(&self, p: &str) -> Result<()> {
        match self.nodes.get(p) {
            Some(n) if n.kind == Kind::Dir => Ok(()),
            Some(_) => Err(FsError::NotDir),
            None => Err(FsError::NotFound),
        }
    }
}

fn prefix_of(p: &str) -> String {
    if p == "/" {
        String::from("/")
    } else {
        let mut s = String::from(p);
        s.push('/');
        s
    }
}

impl Backend for MemFs {
    fn stat(&self, p: &str) -> Result<Meta> {
        let n = self.nodes.get(p).ok_or(FsError::NotFound)?;
        Ok(Meta { kind: n.kind, size: n.data.len() as u64, modified: n.modified })
    }

    fn read_dir(&self, p: &str) -> Result<Vec<Entry>> {
        self.need_dir(p)?;
        let prefix = prefix_of(p);
        let mut out = Vec::new();
        for (k, n) in self.nodes.range(prefix.clone()..) {
            if !k.starts_with(&prefix) {
                break;
            }
            let rest = &k[prefix.len()..];
            if rest.is_empty() || rest.contains('/') {
                continue;
            }
            out.push(Entry {
                name: String::from(rest),
                meta: Meta { kind: n.kind, size: n.data.len() as u64, modified: n.modified },
            });
        }
        Ok(out)
    }

    fn read_file(&self, p: &str) -> Result<Vec<u8>> {
        let n = self.nodes.get(p).ok_or(FsError::NotFound)?;
        if n.kind == Kind::Dir {
            return Err(FsError::IsDir);
        }
        Ok(n.data.clone())
    }

    fn write_file(&mut self, p: &str, data: &[u8]) -> Result<()> {
        if p == "/" {
            return Err(FsError::IsDir);
        }
        self.need_dir(path::parent(p))?;
        if let Some(n) = self.nodes.get(p) {
            if n.kind == Kind::Dir {
                return Err(FsError::IsDir);
            }
        }
        let t = self.tick();
        self.nodes.insert(
            String::from(p),
            Node { kind: Kind::File, data: data.to_vec(), modified: t },
        );
        Ok(())
    }

    fn create_dir(&mut self, p: &str) -> Result<()> {
        if self.nodes.contains_key(p) {
            return Err(FsError::Exists);
        }
        self.need_dir(path::parent(p))?;
        let t = self.tick();
        self.nodes.insert(
            String::from(p),
            Node { kind: Kind::Dir, data: Vec::new(), modified: t },
        );
        Ok(())
    }

    fn remove_file(&mut self, p: &str) -> Result<()> {
        match self.nodes.get(p) {
            None => Err(FsError::NotFound),
            Some(n) if n.kind == Kind::Dir => Err(FsError::IsDir),
            Some(_) => {
                self.nodes.remove(p);
                Ok(())
            }
        }
    }

    fn remove_dir(&mut self, p: &str) -> Result<()> {
        if p == "/" {
            return Err(FsError::Invalid);
        }
        self.need_dir(p)?;
        if !self.read_dir(p)?.is_empty() {
            return Err(FsError::NotEmpty);
        }
        self.nodes.remove(p);
        Ok(())
    }

    fn rename(&mut self, from: &str, to: &str) -> Result<()> {
        if from == "/" || to == "/" {
            return Err(FsError::Invalid);
        }
        if !self.nodes.contains_key(from) {
            return Err(FsError::NotFound);
        }
        if self.nodes.contains_key(to) {
            return Err(FsError::Exists);
        }
        if path::is_within(from, to) {
            return Err(FsError::Invalid);
        }
        self.need_dir(path::parent(to))?;
        let mut keys: Vec<String> = Vec::new();
        let sub = prefix_of(from);
        for (k, _) in self.nodes.range(String::from(from)..) {
            if !k.starts_with(from) {
                break;
            }
            if k == from || k.starts_with(&sub) {
                keys.push(k.clone());
            }
        }
        for k in keys {
            if let Some(n) = self.nodes.remove(&k) {
                let mut nk = String::from(to);
                nk.push_str(&k[from.len()..]);
                self.nodes.insert(nk, n);
            }
        }
        Ok(())
    }
}
