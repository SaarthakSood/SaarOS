//! Quarantine. Runs as the unprivileged desktop user and only ever touches regular files that user owns.
//! add: copy (fsync, size check) -> record in index.tsv (atomic rename) -> remove the original -> chmod 000 the copy. Any failure rolls back, so a file is never lost.
//! restore: refuses to overwrite. delete: permanent (the UI asks first). Nothing the scanner prints is trusted: lstat, O_NOFOLLOW, owner and link-count checks.
//! Store: ~/.hexoshield-quarantine (SAAROS_HEXO_QDIR overrides), manifest index.tsv.
use crate::sys;
use std::fs::{self, DirBuilder, File, OpenOptions, Permissions};
use std::io::{Read, Write};
use std::os::unix::fs::{DirBuilderExt, MetadataExt, OpenOptionsExt, PermissionsExt};
use std::sync::{Mutex, MutexGuard, OnceLock};
use std::time::SystemTime;

pub const Q_MAX: usize = 200;
#[derive(Clone, Debug)]
pub struct Entry {
    pub id: i64,
    pub when: i64,
    pub size: u64,
    pub mode: u32,
    pub path: String,
    pub threat: String,
}
struct Q {
    v: Vec<Entry>,
    loaded: bool,
    next_id: i64,
    idx_mtime: Option<SystemTime>,
    idx_size: u64,
}
fn q() -> MutexGuard<'static, Q> {
    static S: OnceLock<Mutex<Q>> = OnceLock::new();
    S.get_or_init(|| {
        Mutex::new(Q {
            v: vec![],
            loaded: false,
            next_id: 1,
            idx_mtime: None,
            idx_size: 0,
        })
    })
    .lock()
    .unwrap_or_else(|e| e.into_inner())
}
pub fn qdir() -> String {
    match std::env::var("SAAROS_HEXO_QDIR") {
        Ok(e) if e.starts_with('/') => e,
        _ => format!("{}/.hexoshield-quarantine", sys::home_dir()),
    }
}
fn idx_path() -> String {
    format!("{}/index.tsv", qdir())
}
fn item_path(id: i64) -> String {
    format!("{}/{}.q", qdir(), id)
}

fn load(s: &mut Q) {
    s.v.clear();
    s.next_id = 1;
    s.loaded = true;
    s.idx_mtime = None;
    s.idx_size = 0;
    let Ok(m) = fs::metadata(idx_path()) else {
        return;
    };
    s.idx_mtime = m.modified().ok();
    s.idx_size = m.len();
    let Ok(txt) = fs::read_to_string(idx_path()) else {
        return;
    };
    for l in txt.lines() {
        if s.v.len() >= Q_MAX {
            break;
        }
        let f: Vec<&str> = l.splitn(6, '\t').collect();
        if f.len() != 6 {
            continue;
        }
        let (Ok(id), Ok(when), Ok(size), Ok(mode)) = (
            f[0].parse::<i64>(),
            f[1].parse::<i64>(),
            f[2].parse::<u64>(),
            u32::from_str_radix(f[3], 8),
        ) else {
            continue;
        };
        if id < 1 || !f[4].starts_with('/') {
            continue;
        }
        if id >= s.next_id {
            s.next_id = id + 1;
        }
        s.v.push(Entry {
            id,
            when,
            size,
            mode: mode & 0o777,
            path: f[4].to_string(),
            threat: f[5].chars().take(63).collect(),
        });
    }
}
fn refresh(s: &mut Q) {
    match fs::metadata(idx_path()) {
        Ok(m) if s.loaded && m.modified().ok() == s.idx_mtime && m.len() == s.idx_size => return,
        Err(_) if s.loaded && s.v.is_empty() => return,
        _ => {}
    }
    load(s);
}
fn save(s: &mut Q) -> Result<(), String> {
    let e = || "Cannot write the quarantine index".to_string();
    let (ip, tp) = (idx_path(), format!("{}.tmp", idx_path()));
    let mut f = OpenOptions::new()
        .write(true)
        .create(true)
        .truncate(true)
        .mode(0o600)
        .custom_flags(sys::O_NOFOLLOW)
        .open(&tp)
        .map_err(|_| e())?;
    let mut out = String::new();
    for x in &s.v {
        out.push_str(&format!(
            "{}\t{}\t{}\t{:o}\t{}\t{}\n",
            x.id, x.when, x.size, x.mode, x.path, x.threat
        ));
    }
    if f.write_all(out.as_bytes()).is_err() || f.sync_all().is_err() {
        let _ = fs::remove_file(&tp);
        return Err(e());
    }
    drop(f);
    if fs::rename(&tp, &ip).is_err() {
        let _ = fs::remove_file(&tp);
        return Err(e());
    }
    if let Ok(m) = fs::metadata(&ip) {
        s.idx_mtime = m.modified().ok();
        s.idx_size = m.len();
    }
    Ok(())
}
fn ensure_dir() -> Result<(), String> {
    let d = qdir();
    match fs::symlink_metadata(&d) {
        Ok(m) => {
            if !m.is_dir() || m.uid() != sys::euid() {
                return Err("The quarantine folder is not safe to use".into());
            }
            let _ = fs::set_permissions(&d, Permissions::from_mode(0o700));
            Ok(())
        }
        Err(_) => DirBuilder::new()
            .mode(0o700)
            .create(&d)
            .map_err(|_| "Cannot create the quarantine folder".to_string()),
    }
}
/// Copy an already-open file to a NEW path (never overwrites). Returns the byte count.
fn copy_to(mut src: File, dst: &str) -> Result<u64, std::io::Error> {
    let mut o = OpenOptions::new()
        .write(true)
        .create_new(true)
        .mode(0o600)
        .custom_flags(sys::O_NOFOLLOW)
        .open(dst)?;
    let mut buf = vec![0u8; 65536];
    let mut tot = 0u64;
    let r: Result<(), std::io::Error> = (|| {
        loop {
            let n = match src.read(&mut buf) {
                Ok(0) => break,
                Ok(n) => n,
                Err(e) if e.kind() == std::io::ErrorKind::Interrupted => continue,
                Err(e) => return Err(e),
            };
            o.write_all(&buf[..n])?;
            tot += n as u64;
        }
        o.sync_all()
    })();
    drop(o);
    if let Err(e) = r {
        let _ = fs::remove_file(dst);
        return Err(e);
    }
    Ok(tot)
}

pub fn forget() {
    q().loaded = false;
}
pub fn count() -> usize {
    let mut s = q();
    refresh(&mut s);
    s.v.len()
}
/// i = 0 is the newest.
pub fn get(i: usize) -> Option<Entry> {
    let mut s = q();
    refresh(&mut s);
    let n = s.v.len();
    if i < n {
        Some(s.v[n - 1 - i].clone())
    } else {
        None
    }
}

pub fn add(path: &str, threat: &str) -> Result<(), String> {
    let mut s = q();
    refresh(&mut s);
    if !path.starts_with('/') || path.len() >= crate::engine::PATH_MAX {
        return Err("Not an absolute path".into());
    }
    if path.bytes().any(|c| c < 32 || c == 127) {
        return Err("The path contains control characters".into());
    }
    if s.v.len() >= Q_MAX {
        return Err(format!("The quarantine is full ({} files)", Q_MAX));
    }
    let qd = qdir();
    if path.starts_with(&format!("{}/", qd)) {
        return Err("That file is already inside the quarantine folder".into());
    }
    let st = fs::symlink_metadata(path).map_err(|_| "The file no longer exists".to_string())?;
    if !st.file_type().is_file() {
        return Err("Only regular files can be quarantined (not links, folders or devices)".into());
    }
    if st.uid() != sys::euid() {
        return Err("Only your own files can be quarantined".into());
    }
    if st.nlink() > 1 {
        return Err("The file has other hard links".into());
    }
    ensure_dir()?;
    let f = OpenOptions::new()
        .read(true)
        .custom_flags(sys::O_NOFOLLOW)
        .open(path)
        .map_err(|e| format!("Cannot read the file ({})", e))?;
    let st2 = f
        .metadata()
        .map_err(|_| "The file changed while it was being checked".to_string())?;
    if st2.ino() != st.ino() || st2.dev() != st.dev() {
        return Err("The file changed while it was being checked".into());
    }
    let id = s.next_id;
    let dst = item_path(id);
    let tot =
        copy_to(f, &dst).map_err(|e| format!("Could not copy the file into quarantine ({})", e))?;
    if tot != st.size() {
        let _ = fs::remove_file(&dst);
        return Err("The copy did not match the original; nothing was moved".into());
    }
    let th: String = {
        let t = if threat.trim().is_empty() {
            "Unknown"
        } else {
            threat
        };
        t.chars()
            .map(|c| {
                if c == '\t' || c == '\n' || c == '\r' {
                    ' '
                } else {
                    c
                }
            })
            .take(63)
            .collect()
    };
    s.v.push(Entry {
        id,
        when: sys::now_secs(),
        size: tot,
        mode: st.mode() & 0o777,
        path: path.to_string(),
        threat: th,
    });
    s.next_id = id + 1;
    if let Err(e) = save(&mut s) {
        s.v.pop();
        let _ = fs::remove_file(&dst);
        return Err(e);
    }
    if let Err(e) = fs::remove_file(path) {
        s.v.pop();
        let _ = save(&mut s);
        let _ = fs::remove_file(&dst);
        return Err(format!(
            "Could not remove the original ({}); nothing was moved",
            e
        ));
    }
    let _ = fs::set_permissions(&dst, Permissions::from_mode(0));
    Ok(())
}
pub fn restore(id: i64) -> Result<(), String> {
    let mut s = q();
    refresh(&mut s);
    let i =
        s.v.iter()
            .position(|e| e.id == id)
            .ok_or("That file is not in the quarantine")?;
    let e = s.v[i].clone();
    if fs::symlink_metadata(&e.path).is_ok() {
        return Err(
            "A file already exists at the original location; nothing was overwritten".into(),
        );
    }
    let dir = match e.path.rfind('/') {
        Some(0) => "/".to_string(),
        Some(p) => e.path[..p].to_string(),
        None => return Err("Bad original path".into()),
    };
    if !fs::metadata(&dir).map(|m| m.is_dir()).unwrap_or(false) {
        return Err("The original folder no longer exists".into());
    }
    let src = item_path(id);
    let _ = fs::set_permissions(&src, Permissions::from_mode(0o400));
    let f = OpenOptions::new()
        .read(true)
        .custom_flags(sys::O_NOFOLLOW)
        .open(&src)
        .map_err(|x| format!("The quarantined copy is missing ({})", x))?;
    let tot = match copy_to(f, &e.path) {
        Ok(t) => t,
        Err(x) => {
            let _ = fs::set_permissions(&src, Permissions::from_mode(0));
            return Err(format!("Could not restore the file ({})", x));
        }
    };
    if tot != e.size {
        let _ = fs::remove_file(&e.path);
        let _ = fs::set_permissions(&src, Permissions::from_mode(0));
        return Err("The restored copy did not match; nothing was changed".into());
    }
    let _ = fs::set_permissions(&e.path, Permissions::from_mode(e.mode & 0o777));
    s.v.remove(i);
    if let Err(x) = save(&mut s) {
        let _ = fs::set_permissions(&src, Permissions::from_mode(0));
        return Err(x);
    }
    let _ = fs::remove_file(&src);
    Ok(())
}
pub fn delete(id: i64) -> Result<(), String> {
    let mut s = q();
    refresh(&mut s);
    let i =
        s.v.iter()
            .position(|e| e.id == id)
            .ok_or("That file is not in the quarantine")?;
    match fs::remove_file(item_path(id)) {
        Ok(_) => {}
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => {}
        Err(e) => return Err(format!("Could not delete the quarantined copy ({})", e)),
    }
    s.v.remove(i);
    save(&mut s)
}
