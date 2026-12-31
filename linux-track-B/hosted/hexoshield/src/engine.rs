//! Scanner driver: launches the separately installed ClamAV (`clamscan`) as an unprivileged child, reads its output, keeps a short
//! log and a persistent history. SCAN ONLY: nothing here deletes, moves or edits a scanned file. The scan path is one argv entry (no shell);
//! only absolute paths of existing files/folders are accepted.
use crate::sys::{self, notify};
use std::fs::{self, File};
use std::io::{Read, Write};
use std::os::fd::{FromRawFd, OwnedFd};
use std::os::unix::process::{CommandExt, ExitStatusExt};
use std::process::{Child, Command, Stdio};
use std::sync::{Mutex, MutexGuard, OnceLock};

pub const PATH_MAX: usize = 400;
pub const LINE: usize = 480;
pub const LOG_LINES: usize = 200;
pub const HIST_MAX: usize = 50;
pub const CLEAN: i32 = 0;
pub const DETECTED: i32 = 1;
pub const ERROR: i32 = 2;
pub const STOPPED: i32 = 3;

#[derive(Clone, Debug)]
pub struct Hist {
    pub when: i64,
    pub result: i32,
    pub threats: i32,
    pub secs: i32,
    pub path: String,
}
struct Job {
    child: Child,
    rd: File,
    t0: i64,
    partial: Vec<u8>,
    stopping: bool,
}
struct State {
    job: Option<Job>,
    path: String,
    log: Vec<String>,
    logseq: i32,
    hist: Vec<Hist>,
    hist_loaded: bool,
    threats: i32,
    first: String,
}
fn st() -> MutexGuard<'static, State> {
    static S: OnceLock<Mutex<State>> = OnceLock::new();
    S.get_or_init(|| {
        Mutex::new(State {
            job: None,
            path: String::new(),
            log: vec![],
            logseq: 0,
            hist: vec![],
            hist_loaded: false,
            threats: 0,
            first: String::new(),
        })
    })
    .lock()
    .unwrap_or_else(|e| e.into_inner())
}

/// Path of clamscan, or None. SAAROS_HEXO_ENGINE overrides (tests).
pub fn engine() -> Option<String> {
    if let Ok(e) = std::env::var("SAAROS_HEXO_ENGINE") {
        return if sys::access_ok(&e, sys::X_OK) {
            Some(e)
        } else {
            None
        };
    }
    [
        "/usr/bin/clamscan",
        "/usr/local/bin/clamscan",
        "/bin/clamscan",
    ]
    .iter()
    .find(|c| sys::access_ok(c, sys::X_OK))
    .map(|c| c.to_string())
}
/// User-owned signature folder written by update.rs (freshclam needs no root there).
pub fn user_db_dir() -> Option<String> {
    Some(format!("{}/.hexoshield-db", sys::home_dir()))
}
/// SAAROS_HEXO_DB wins (tests); otherwise the user folder once it holds a database; otherwise None = ClamAV's system default.
fn db_dir() -> Option<String> {
    if let Some(e) = std::env::var("SAAROS_HEXO_DB")
        .ok()
        .filter(|s| !s.is_empty())
    {
        return Some(e);
    }
    let d = user_db_dir()?;
    if ["main.cvd", "main.cld"]
        .iter()
        .any(|n| sys::access_ok(&format!("{}/{}", d, n), sys::R_OK))
    {
        Some(d)
    } else {
        None
    }
}
fn sig_dir() -> String {
    std::env::var("SAAROS_HEXO_SIGDIR").unwrap_or_else(|_| "/var/lib/clamav".to_string())
}
fn hist_file() -> Option<String> {
    if let Ok(e) = std::env::var("SAAROS_HEXO_HISTORY") {
        return Some(e);
    }
    let h = std::env::var("SAAROS_HOME")
        .or_else(|_| std::env::var("HOME"))
        .ok()?;
    Some(format!("{}/.hexoshield-history", h))
}

/// Folder clamscan really reads: the user folder once it holds a database, else ClamAV's system folder.
pub fn db_path() -> String {
    db_dir().unwrap_or_else(sig_dir)
}

/// Age in days of the newest signature file (daily/main .cvd/.cld); -1 = none found.
pub fn signature_age_days() -> i32 {
    let d = db_dir().unwrap_or_else(sig_dir);
    let mut best: Option<std::time::SystemTime> = None;
    for n in ["daily.cld", "daily.cvd", "main.cld", "main.cvd"] {
        if let Ok(m) = fs::metadata(format!("{}/{}", d, n)) {
            if let Ok(t) = m.modified() {
                if best.map_or(true, |b| t > b) {
                    best = Some(t);
                }
            }
        }
    }
    match best {
        None => {
            if db_dir().is_some() && sys::access_ok(&d, sys::R_OK) {
                0
            } else {
                -1
            }
        } // test hook: a custom DB folder counts as fresh
        Some(t) => {
            let a = std::time::SystemTime::now()
                .duration_since(t)
                .map(|x| (x.as_secs() / 86400) as i32)
                .unwrap_or(0);
            a.max(0)
        }
    }
}

fn log_add(s: &mut State, line: &str) {
    if s.log.len() == LOG_LINES {
        s.log.remove(0);
    }
    s.log.push(line.chars().take(LINE - 1).collect());
    s.logseq += 1;
}
pub fn log_lines() -> Vec<String> {
    st().log.clone()
}
pub fn log_count() -> usize {
    st().log.len()
}
pub fn log_seq() -> i32 {
    st().logseq
}

fn hist_load(s: &mut State) {
    if s.hist_loaded {
        return;
    }
    s.hist_loaded = true;
    let Some(p) = hist_file() else { return };
    let Ok(txt) = fs::read_to_string(p) else {
        return;
    };
    for l in txt.lines() {
        if s.hist.len() >= HIST_MAX {
            break;
        }
        let f: Vec<&str> = l.splitn(5, '\t').collect();
        if f.len() != 5 {
            continue;
        }
        let (Ok(w), Ok(r), Ok(t), Ok(sec)) = (
            f[0].parse::<i64>(),
            f[1].parse::<i32>(),
            f[2].parse::<i32>(),
            f[3].parse::<i32>(),
        ) else {
            continue;
        };
        if !(0..=3).contains(&r) {
            continue;
        }
        s.hist.push(Hist {
            when: w,
            result: r,
            threats: t,
            secs: sec,
            path: f[4].chars().take(PATH_MAX - 1).collect(),
        });
    }
}
fn hist_save(s: &State) {
    let Some(p) = hist_file() else { return };
    let Ok(mut f) = File::create(p) else { return };
    for h in &s.hist {
        let _ = writeln!(
            f,
            "{}\t{}\t{}\t{}\t{}",
            h.when, h.result, h.threats, h.secs, h.path
        );
    }
}
pub fn hist_count() -> usize {
    let mut s = st();
    hist_load(&mut s);
    s.hist.len()
}
/// 0 = newest
pub fn hist(i: usize) -> Option<Hist> {
    let mut s = st();
    hist_load(&mut s);
    let n = s.hist.len();
    if i < n {
        Some(s.hist[n - 1 - i].clone())
    } else {
        None
    }
}
fn hist_add(s: &mut State, result: i32, threats: i32, secs: i32) {
    hist_load(s);
    if s.hist.len() == HIST_MAX {
        s.hist.remove(0);
    }
    let path = s.path.clone();
    s.hist.push(Hist {
        when: sys::now_secs(),
        result,
        threats,
        secs,
        path,
    });
    hist_save(s);
}

/// Absolute, short, free of control characters, exists (file or folder).
pub fn path_ok(p: &str) -> bool {
    if !p.starts_with('/') || p.len() >= PATH_MAX || p.bytes().any(|c| c < 32 || c == 127) {
        return false;
    }
    fs::metadata(p)
        .map(|m| m.is_dir() || m.is_file())
        .unwrap_or(false)
}

// ---------- exclusions: absolute paths the user chose to skip (folders or files). Stored one per line, never trusted: re-validated on every read ----------
pub const EXCL_MAX: usize = 20;
fn excl_file() -> Option<String> {
    if let Ok(e) = std::env::var("SAAROS_HEXO_EXCL") {
        return Some(e);
    }
    let h = std::env::var("SAAROS_HOME")
        .or_else(|_| std::env::var("HOME"))
        .ok()?;
    Some(format!("{}/.hexoshield-exclusions", h))
}
pub fn excl_list() -> Vec<String> {
    let Some(p) = excl_file() else { return vec![] };
    let Ok(t) = fs::read_to_string(p) else {
        return vec![];
    };
    let mut v: Vec<String> = vec![];
    for l in t.lines() {
        if v.len() >= EXCL_MAX {
            break;
        }
        if l.len() > 1
            && l.starts_with('/')
            && l.len() < PATH_MAX
            && !l.bytes().any(|c| c < 32 || c == 127)
            && !v.iter().any(|x| x == l)
        {
            v.push(l.to_string());
        }
    }
    v
}
fn excl_save(v: &[String]) -> Result<(), String> {
    let p = excl_file().ok_or("no home folder")?;
    let tmp = format!("{}.tmp", p);
    fs::write(
        &tmp,
        v.iter().map(|x| format!("{}\n", x)).collect::<String>(),
    )
    .map_err(|e| e.to_string())?;
    fs::rename(&tmp, &p).map_err(|e| e.to_string())
}
/// Err(text) is shown to the user as is.
pub fn excl_add(path: &str) -> Result<(), String> {
    let p = if path.len() > 1 {
        path.trim_end_matches('/')
    } else {
        path
    };
    if p.len() < 2 {
        return Err("The whole system cannot be excluded.".into());
    }
    if !path_ok(p) {
        return Err("That path does not exist.".into());
    }
    let mut v = excl_list();
    if v.iter().any(|x| x == p) {
        return Err("Already excluded.".into());
    }
    if v.len() >= EXCL_MAX {
        return Err(format!("At most {} exclusions.", EXCL_MAX));
    }
    v.push(p.to_string());
    excl_save(&v)
}
pub fn excl_remove(i: usize) -> bool {
    let mut v = excl_list();
    if i >= v.len() {
        return false;
    }
    v.remove(i);
    excl_save(&v).is_ok()
}
fn re_escape(p: &str) -> String {
    let mut o = String::new();
    for c in p.chars() {
        if "\\.^$|()[]{}*+?".contains(c) {
            o.push('\\');
        }
        o.push(c);
    }
    o
}
/// clamscan arguments for the current exclusions (folders: whole subtree, files: exact path). Empty when none.
fn excl_args() -> Vec<String> {
    excl_list()
        .iter()
        .map(|p| {
            if fs::metadata(p).map(|m| m.is_dir()).unwrap_or(false) {
                format!("--exclude-dir=^{}(/.*)?$", re_escape(p))
            } else {
                format!("--exclude=^{}$", re_escape(p))
            }
        })
        .collect()
}

pub fn busy() -> bool {
    st().job.is_some()
}
pub fn threats() -> i32 {
    st().threats
}
pub fn first_threat() -> String {
    st().first.clone()
}
pub fn elapsed() -> i32 {
    let s = st();
    s.job
        .as_ref()
        .map_or(0, |j| (sys::now_secs() - j.t0) as i32)
}
pub fn scan_path() -> String {
    st().path.clone()
}

/// 0 started, -1 busy, -2 no engine, -3 bad path, -4 system error
pub fn scan_start(path: &str) -> i32 {
    let mut s = st();
    if s.job.is_some() {
        return -1;
    }
    let Some(eng) = engine() else { return -2 };
    if !path_ok(path) {
        return -3;
    }
    let mut fds = [0i32; 2];
    if unsafe { sys::pipe(fds.as_mut_ptr()) } < 0 {
        return -4;
    }
    let (rd, wr) = unsafe { (File::from_raw_fd(fds[0]), OwnedFd::from_raw_fd(fds[1])) };
    let Ok(wr2) = wr.try_clone() else { return -4 };
    let mut cmd = Command::new(&eng);
    cmd.args(["--recursive", "--infected", "--no-summary"]);
    if let Some(db) = db_dir() {
        cmd.arg(format!("--database={}", db));
    }
    let ex = excl_args();
    cmd.args(&ex);
    cmd.arg(path)
        .stdin(Stdio::null())
        .stdout(Stdio::from(wr))
        .stderr(Stdio::from(wr2))
        .process_group(0);
    unsafe {
        cmd.pre_exec(|| {
            sys::signal(sys::SIGPIPE, 0);
            sys::nice(10);
            Ok(())
        });
    }
    let child = match cmd.spawn() {
        Ok(c) => c,
        Err(_) => return -4,
    };
    drop(cmd);
    unsafe {
        let fl = sys::fcntl(fds[0], sys::F_GETFL, 0);
        sys::fcntl(fds[0], sys::F_SETFL, fl | sys::O_NONBLOCK);
        sys::fcntl(fds[0], sys::F_SETFD, sys::FD_CLOEXEC);
    }
    s.job = Some(Job {
        child,
        rd,
        t0: sys::now_secs(),
        partial: vec![],
        stopping: false,
    });
    s.threats = 0;
    s.first.clear();
    s.path = path.chars().take(PATH_MAX - 1).collect();
    s.log.clear();
    s.logseq += 1;
    let m = format!(
        "Starting recursive scan: {}",
        &s.path.chars().take(380).collect::<String>()
    );
    log_add(&mut s, &m);
    if !ex.is_empty() {
        let m = format!(
            "{} excluded path{} skipped (Settings).",
            ex.len(),
            if ex.len() == 1 { " is" } else { "s are" }
        );
        log_add(&mut s, &m);
    }
    0
}

fn take_line(s: &mut State, l: &str) {
    if l.is_empty() {
        return;
    }
    log_add(s, l);
    if l.len() > 7 && l.ends_with(" FOUND") {
        s.threats += 1;
        if s.first.is_empty() {
            s.first = l[..l.len() - 6].chars().take(PATH_MAX + 63).collect();
        }
    }
}
fn drain(s: &mut State) {
    let mut lines: Vec<String> = vec![];
    if let Some(j) = s.job.as_mut() {
        let mut b = [0u8; 512];
        loop {
            match j.rd.read(&mut b) {
                Ok(0) => break,
                Ok(n) => {
                    for &c in &b[..n] {
                        if c == b'\n' {
                            lines.push(String::from_utf8_lossy(&j.partial).into_owned());
                            j.partial.clear();
                        } else if c != b'\r' && j.partial.len() < LINE - 1 {
                            j.partial.push(c);
                        }
                    }
                }
                Err(e) if e.kind() == std::io::ErrorKind::WouldBlock => break,
                Err(e) if e.kind() == std::io::ErrorKind::Interrupted => continue,
                Err(_) => break,
            }
        }
    }
    for l in lines {
        take_line(s, &l);
    }
}
/// Call every frame; true on the frame a scan finished.
pub fn poll() -> bool {
    let mut s = st();
    if s.job.is_none() {
        return false;
    }
    drain(&mut s);
    let status = match s.job.as_mut().unwrap().child.try_wait() {
        Ok(Some(x)) => x,
        _ => return false,
    };
    drain(&mut s);
    let mut job = s.job.take().unwrap();
    if !job.partial.is_empty() {
        let l = String::from_utf8_lossy(&job.partial).into_owned();
        take_line(&mut s, &l);
        job.partial.clear();
    }
    let secs = (sys::now_secs() - job.t0) as i32;
    let code = status.code();
    let result = if job.stopping {
        STOPPED
    } else if code == Some(0) {
        CLEAN
    } else if code == Some(1) {
        DETECTED
    } else {
        ERROR
    };
    let t = s.threats;
    let m = match result {
        CLEAN => "Scan completed. ClamAV reported no infected files.".to_string(),
        DETECTED => format!(
            "Scan completed. {} infected file{} reported. Nothing was changed or removed.",
            t,
            if t == 1 { "" } else { "s" }
        ),
        STOPPED => "Scan stopped.".to_string(),
        _ => format!(
            "Scanner exited with code {}. Check the ClamAV signatures.",
            code.unwrap_or_else(|| status.signal().map_or(-1, |x| -x))
        ),
    };
    log_add(&mut s, &m);
    hist_add(&mut s, result, t, secs);
    drop(s);
    match result {
        DETECTED => notify(
            "Threat detected",
            &format!(
                "{} detection{}. Open HexoShield for details.",
                t,
                if t == 1 { "" } else { "s" }
            ),
        ),
        CLEAN => notify("Scan finished", "No threats found."),
        ERROR => notify("Scan failed", "The scanner could not finish."),
        _ => {}
    }
    true
}
pub fn scan_stop() {
    let mut s = st();
    let Some(j) = s.job.as_mut() else { return };
    if j.stopping {
        return;
    }
    j.stopping = true;
    let pid = j.child.id() as i32;
    unsafe {
        sys::kill(-pid, sys::SIGTERM);
        sys::kill(pid, sys::SIGTERM);
    }
}
