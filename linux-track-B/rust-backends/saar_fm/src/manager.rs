use crate::path;
use crate::vfs::*;
use alloc::{boxed::Box, format, string::{String, ToString}, vec, vec::Vec};
use core::cmp::Ordering;

pub const TRASH_DIR: &str = "/.trash";
const TRASH_INDEX: &str = "/.trash/.index";

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum SortKey {
    Name,
    Size,
    Modified,
    Type,
}

impl SortKey {
    pub fn from_i32(v: i32) -> SortKey {
        match v {
            1 => SortKey::Size,
            2 => SortKey::Modified,
            3 => SortKey::Type,
            _ => SortKey::Name,
        }
    }
}

#[derive(Clone, Debug)]
pub struct ListOptions {
    pub sort: SortKey,
    pub descending: bool,
    pub show_hidden: bool,
    /// Substring (case-insensitive) or glob (`*`, `?`) filter.
    pub filter: Option<String>,
}

impl Default for ListOptions {
    fn default() -> Self {
        ListOptions { sort: SortKey::Name, descending: false, show_hidden: false, filter: None }
    }
}

#[derive(Clone, Debug)]
pub struct TrashItem {
    pub id: u64,
    pub name: String,
    pub original_dir: String,
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum ClipMode {
    Copy,
    Cut,
}

struct Clip {
    mode: ClipMode,
    paths: Vec<String>,
}

pub struct FileManager {
    fs: Box<dyn Backend>,
    cwd: String,
    back: Vec<String>,
    fwd: Vec<String>,
    clip: Option<Clip>,
    trash: Vec<TrashItem>,
    next_id: u64,
}

fn cmp_ci(a: &str, b: &str) -> Ordering {
    a.chars().flat_map(char::to_lowercase).cmp(b.chars().flat_map(char::to_lowercase))
}

fn glob_match(pat: &[char], s: &[char]) -> bool {
    let (mut p, mut i) = (0usize, 0usize);
    let (mut star, mut mark) = (usize::MAX, 0usize);
    while i < s.len() {
        if p < pat.len() && (pat[p] == '?' || pat[p] == s[i]) {
            p += 1;
            i += 1;
        } else if p < pat.len() && pat[p] == '*' {
            star = p;
            mark = i;
            p += 1;
        } else if star != usize::MAX {
            p = star + 1;
            mark += 1;
            i = mark;
        } else {
            return false;
        }
    }
    while p < pat.len() && pat[p] == '*' {
        p += 1;
    }
    p == pat.len()
}

/// Glob if the query has `*`/`?`, otherwise case-insensitive substring.
pub fn matches_query(query: &str, name: &str) -> bool {
    let q: String = query.chars().flat_map(char::to_lowercase).collect();
    let n: String = name.chars().flat_map(char::to_lowercase).collect();
    if q.contains('*') || q.contains('?') {
        let qc: Vec<char> = q.chars().collect();
        let nc: Vec<char> = n.chars().collect();
        glob_match(&qc, &nc)
    } else {
        n.contains(&q)
    }
}

fn validate_name(n: &str) -> Result<()> {
    if n.is_empty() || n == "." || n == ".." || n.contains('/') || n.chars().any(|c| c.is_control()) {
        return Err(FsError::Invalid);
    }
    Ok(())
}

impl FileManager {
    pub fn new(fs: Box<dyn Backend>) -> Self {
        let mut m = FileManager {
            fs,
            cwd: String::from("/"),
            back: Vec::new(),
            fwd: Vec::new(),
            clip: None,
            trash: Vec::new(),
            next_id: 1,
        };
        m.load_trash();
        m
    }

    // ---------- paths / navigation ----------

    pub fn cwd(&self) -> &str {
        &self.cwd
    }

    pub fn resolve(&self, p: &str) -> String {
        if p.starts_with('/') {
            path::normalize(p)
        } else {
            path::join(&self.cwd, p)
        }
    }

    pub fn chdir(&mut self, p: &str) -> Result<()> {
        let np = self.resolve(p);
        if self.fs.stat(&np)?.kind != Kind::Dir {
            return Err(FsError::NotDir);
        }
        if np != self.cwd {
            let old = core::mem::replace(&mut self.cwd, np);
            self.back.push(old);
            self.fwd.clear();
        }
        Ok(())
    }

    pub fn go_back(&mut self) -> Result<()> {
        let prev = self.back.pop().ok_or(FsError::NotFound)?;
        let old = core::mem::replace(&mut self.cwd, prev);
        self.fwd.push(old);
        Ok(())
    }

    pub fn go_forward(&mut self) -> Result<()> {
        let next = self.fwd.pop().ok_or(FsError::NotFound)?;
        let old = core::mem::replace(&mut self.cwd, next);
        self.back.push(old);
        Ok(())
    }

    pub fn go_up(&mut self) -> Result<()> {
        let p = String::from(path::parent(&self.cwd));
        self.chdir(&p)
    }

    pub fn can_go_back(&self) -> bool {
        !self.back.is_empty()
    }
    pub fn can_go_forward(&self) -> bool {
        !self.fwd.is_empty()
    }

    // ---------- listing / info ----------

    pub fn list(&self, p: &str, o: &ListOptions) -> Result<Vec<Entry>> {
        let p = self.resolve(p);
        let mut v = self.fs.read_dir(&p)?;
        v.retain(|e| {
            (o.show_hidden || !e.name.starts_with('.'))
                && o.filter.as_ref().map_or(true, |f| matches_query(f, &e.name))
        });
        v.sort_by(|a, b| {
            let (ad, bd) = (a.meta.kind == Kind::Dir, b.meta.kind == Kind::Dir);
            if ad != bd {
                return if ad { Ordering::Less } else { Ordering::Greater };
            }
            let by_name = || cmp_ci(&a.name, &b.name);
            let ord = match o.sort {
                SortKey::Name => by_name(),
                SortKey::Size => a.meta.size.cmp(&b.meta.size).then_with(by_name),
                SortKey::Modified => a.meta.modified.cmp(&b.meta.modified).then_with(by_name),
                SortKey::Type => cmp_ci(path::extension(&a.name), path::extension(&b.name)).then_with(by_name),
            };
            if o.descending { ord.reverse() } else { ord }
        });
        Ok(v)
    }

    pub fn stat(&self, p: &str) -> Result<Meta> {
        self.fs.stat(&self.resolve(p))
    }

    pub fn exists(&self, p: &str) -> bool {
        self.fs.stat(&self.resolve(p)).is_ok()
    }

    /// Total size of a file or directory tree.
    pub fn dir_size(&self, p: &str) -> Result<u64> {
        let root = self.resolve(p);
        let m = self.fs.stat(&root)?;
        if m.kind == Kind::File {
            return Ok(m.size);
        }
        let mut total = 0u64;
        let mut stack = vec![root];
        while let Some(d) = stack.pop() {
            for e in self.fs.read_dir(&d)? {
                match e.meta.kind {
                    Kind::File => total += e.meta.size,
                    Kind::Dir => stack.push(path::join(&d, &e.name)),
                }
            }
        }
        Ok(total)
    }

    /// Recursive search below `root`. Query = substring or glob. Trash is skipped.
    pub fn search(&self, root: &str, query: &str, max: usize) -> Result<Vec<String>> {
        let root = self.resolve(root);
        self.fs.stat(&root)?;
        let mut out = Vec::new();
        let mut stack = vec![root];
        'outer: while let Some(d) = stack.pop() {
            let Ok(list) = self.fs.read_dir(&d) else { continue };
            for e in list {
                let full = path::join(&d, &e.name);
                if full == TRASH_DIR {
                    continue;
                }
                if matches_query(query, &e.name) {
                    out.push(full.clone());
                    if out.len() >= max {
                        break 'outer;
                    }
                }
                if e.meta.kind == Kind::Dir {
                    stack.push(full);
                }
            }
        }
        out.sort_by(|a, b| cmp_ci(a, b));
        Ok(out)
    }

    // ---------- create / read / write ----------

    pub fn mkdir(&mut self, p: &str) -> Result<String> {
        let p = self.resolve(p);
        self.fs.create_dir(&p)?;
        Ok(p)
    }

    pub fn mkdir_p(&mut self, p: &str) -> Result<String> {
        let p = self.resolve(p);
        let mut cur = String::new();
        for part in p.split('/').filter(|s| !s.is_empty()) {
            cur.push('/');
            cur.push_str(part);
            match self.fs.stat(&cur) {
                Ok(m) if m.kind == Kind::Dir => {}
                Ok(_) => return Err(FsError::NotDir),
                Err(FsError::NotFound) => self.fs.create_dir(&cur)?,
                Err(e) => return Err(e),
            }
        }
        Ok(p)
    }

    pub fn create_file(&mut self, p: &str) -> Result<String> {
        let p = self.resolve(p);
        if self.fs.stat(&p).is_ok() {
            return Err(FsError::Exists);
        }
        self.fs.write_file(&p, &[])?;
        Ok(p)
    }

    pub fn read(&self, p: &str) -> Result<Vec<u8>> {
        self.fs.read_file(&self.resolve(p))
    }

    pub fn read_text(&self, p: &str) -> Result<String> {
        let b = self.read(p)?;
        String::from_utf8(b).map_err(|_| FsError::Invalid)
    }

    pub fn write(&mut self, p: &str, data: &[u8]) -> Result<()> {
        let p = self.resolve(p);
        self.fs.write_file(&p, data)
    }

    // ---------- rename / copy / move / delete ----------

    pub fn rename(&mut self, p: &str, new_name: &str) -> Result<String> {
        validate_name(new_name)?;
        let src = self.resolve(p);
        if src == "/" {
            return Err(FsError::Invalid);
        }
        let dest = path::join(path::parent(&src), new_name);
        if dest == src {
            return Ok(dest);
        }
        self.fs.rename(&src, &dest)?;
        Ok(dest)
    }

    fn unique_path(&self, dir: &str, name: &str) -> String {
        let first = path::join(dir, name);
        if matches!(self.fs.stat(&first), Err(FsError::NotFound)) {
            return first;
        }
        let (stem, ext) = match name.rfind('.') {
            Some(i) if i > 0 => (&name[..i], &name[i..]),
            _ => (name, ""),
        };
        let mut n = 1u32;
        loop {
            let cand = path::join(dir, &format!("{} ({}){}", stem, n, ext));
            if matches!(self.fs.stat(&cand), Err(FsError::NotFound)) {
                return cand;
            }
            n += 1;
        }
    }

    fn copy_rec(&mut self, src: &str, dest: &str) -> Result<()> {
        let m = self.fs.stat(src)?;
        match m.kind {
            Kind::File => {
                let data = self.fs.read_file(src)?;
                self.fs.write_file(dest, &data)
            }
            Kind::Dir => {
                self.fs.create_dir(dest)?;
                for e in self.fs.read_dir(src)? {
                    self.copy_rec(&path::join(src, &e.name), &path::join(dest, &e.name))?;
                }
                Ok(())
            }
        }
    }

    fn remove_rec(&mut self, p: &str) -> Result<()> {
        match self.fs.stat(p)?.kind {
            Kind::File => self.fs.remove_file(p),
            Kind::Dir => {
                for e in self.fs.read_dir(p)? {
                    self.remove_rec(&path::join(p, &e.name))?;
                }
                self.fs.remove_dir(p)
            }
        }
    }

    fn move_raw(&mut self, src: &str, dest: &str) -> Result<()> {
        match self.fs.rename(src, dest) {
            Err(FsError::Io) => {
                self.copy_rec(src, dest)?;
                self.remove_rec(src)
            }
            r => r,
        }
    }

    fn check_target(&self, src: &str, dst_dir: &str) -> Result<()> {
        if src == "/" {
            return Err(FsError::Invalid);
        }
        let sm = self.fs.stat(src)?;
        if self.fs.stat(dst_dir)?.kind != Kind::Dir {
            return Err(FsError::NotDir);
        }
        if sm.kind == Kind::Dir && path::is_within(src, dst_dir) {
            return Err(FsError::Invalid); // into itself
        }
        Ok(())
    }

    /// Copy `src` into directory `dst_dir`; returns the new path (auto-renamed on clash).
    pub fn copy(&mut self, src: &str, dst_dir: &str) -> Result<String> {
        let (src, dst) = (self.resolve(src), self.resolve(dst_dir));
        self.check_target(&src, &dst)?;
        let dest = self.unique_path(&dst, path::file_name(&src));
        self.copy_rec(&src, &dest)?;
        Ok(dest)
    }

    /// Move `src` into directory `dst_dir`; returns the new path.
    pub fn move_to(&mut self, src: &str, dst_dir: &str) -> Result<String> {
        let (src, dst) = (self.resolve(src), self.resolve(dst_dir));
        self.check_target(&src, &dst)?;
        if path::parent(&src) == dst {
            return Ok(src);
        }
        let dest = self.unique_path(&dst, path::file_name(&src));
        self.move_raw(&src, &dest)?;
        Ok(dest)
    }

    /// Permanently delete (recursive). Never touches `/`.
    pub fn delete(&mut self, p: &str) -> Result<()> {
        let p = self.resolve(p);
        if p == "/" {
            return Err(FsError::Invalid);
        }
        self.remove_rec(&p)
    }

    // ---------- trash ----------

    fn load_trash(&mut self) {
        let Ok(b) = self.fs.read_file(TRASH_INDEX) else { return };
        let Ok(s) = core::str::from_utf8(&b) else { return };
        for line in s.lines() {
            let mut it = line.splitn(3, '\t');
            if let (Some(id), Some(name), Some(dir)) = (it.next(), it.next(), it.next()) {
                if let Ok(id) = id.parse::<u64>() {
                    self.next_id = self.next_id.max(id + 1);
                    self.trash.push(TrashItem { id, name: name.to_string(), original_dir: dir.to_string() });
                }
            }
        }
    }

    fn save_trash(&mut self) -> Result<()> {
        let mut s = String::new();
        for t in &self.trash {
            s.push_str(&format!("{}\t{}\t{}\n", t.id, t.name, t.original_dir));
        }
        self.fs.write_file(TRASH_INDEX, s.as_bytes())
    }

    fn trash_path(id: u64) -> String {
        format!("{}/{}", TRASH_DIR, id)
    }

    /// Move to trash (recoverable). Returns the trash id.
    pub fn trash(&mut self, p: &str) -> Result<u64> {
        let src = self.resolve(p);
        if src == "/" || path::is_within(TRASH_DIR, &src) {
            return Err(FsError::Invalid);
        }
        self.fs.stat(&src)?;
        if self.fs.stat(TRASH_DIR).is_err() {
            self.fs.create_dir(TRASH_DIR)?;
        }
        let id = self.next_id;
        self.next_id += 1;
        self.move_raw(&src, &Self::trash_path(id))?;
        self.trash.push(TrashItem {
            id,
            name: path::file_name(&src).to_string(),
            original_dir: path::parent(&src).to_string(),
        });
        self.save_trash()?;
        Ok(id)
    }

    pub fn trash_items(&self) -> &[TrashItem] {
        &self.trash
    }

    pub fn restore(&mut self, id: u64) -> Result<String> {
        let idx = self.trash.iter().position(|t| t.id == id).ok_or(FsError::NotFound)?;
        let item = self.trash[idx].clone();
        self.mkdir_p(&item.original_dir)?;
        let dest = self.unique_path(&item.original_dir, &item.name);
        self.move_raw(&Self::trash_path(id), &dest)?;
        self.trash.remove(idx);
        self.save_trash()?;
        Ok(dest)
    }

    pub fn purge(&mut self, id: u64) -> Result<()> {
        let idx = self.trash.iter().position(|t| t.id == id).ok_or(FsError::NotFound)?;
        match self.remove_rec(&Self::trash_path(id)) {
            Ok(()) | Err(FsError::NotFound) => {}
            Err(e) => return Err(e),
        }
        self.trash.remove(idx);
        self.save_trash()
    }

    pub fn empty_trash(&mut self) -> Result<()> {
        let ids: Vec<u64> = self.trash.iter().map(|t| t.id).collect();
        for id in ids {
            self.purge(id)?;
        }
        Ok(())
    }

    // ---------- clipboard ----------

    pub fn clipboard_set(&mut self, paths: &[String], cut: bool) {
        let paths = paths.iter().map(|p| self.resolve(p)).collect();
        self.clip = Some(Clip { mode: if cut { ClipMode::Cut } else { ClipMode::Copy }, paths });
    }

    pub fn clipboard_len(&self) -> usize {
        self.clip.as_ref().map_or(0, |c| c.paths.len())
    }

    /// Paste into `dst_dir`; returns new paths. Cut clipboard is cleared afterwards.
    pub fn paste(&mut self, dst_dir: &str) -> Result<Vec<String>> {
        let (mode, paths) = match &self.clip {
            Some(c) => (c.mode, c.paths.clone()),
            None => return Err(FsError::NotFound),
        };
        let mut out = Vec::new();
        for p in &paths {
            let r = if mode == ClipMode::Copy { self.copy(p, dst_dir)? } else { self.move_to(p, dst_dir)? };
            out.push(r);
        }
        if mode == ClipMode::Cut {
            self.clip = None;
        }
        Ok(out)
    }
}
