//! Database updater: downloads ClamAV CVD databases from the project's GitHub release.
//! It checks each asset against database-manifest.json (size + SHA-256), stages all files, and swaps
//! the database directory only after every check succeeds. The manifest is not independently signed.
use crate::engine;
use crate::sys::{self, notify};
use std::fs::{self, File};
use std::io::Read;
use std::os::fd::{FromRawFd, OwnedFd};
use std::os::unix::process::{CommandExt, ExitStatusExt};
use std::process::{Child, Command, Stdio};
use std::sync::{Mutex, MutexGuard, OnceLock};

pub const LINE: usize = 160;
const TIMEOUT_S: i64 = 1800;
pub const NONE: i32 = -1;
pub const OK: i32 = 0;
pub const FAIL: i32 = 1;

struct Job {
    child: Child,
    rd: File,
    t0: i64,
    partial: Vec<u8>,
    killed: bool,
}
struct State {
    job: Option<Job>,
    msg: String,
    result: i32,
    seq: i32,
}
fn st() -> MutexGuard<'static, State> {
    static S: OnceLock<Mutex<State>> = OnceLock::new();
    S.get_or_init(|| {
        Mutex::new(State {
            job: None,
            msg: String::new(),
            result: NONE,
            seq: 0,
        })
    })
    .lock()
    .unwrap_or_else(|e| e.into_inner())
}

/// Required downloader and checksum utility. Environment overrides are test hooks.
fn curl_tool() -> Option<String> {
    if let Ok(e) = std::env::var("SAAROS_HEXO_CURL") {
        return if sys::access_ok(&e, sys::X_OK) {
            Some(e)
        } else {
            None
        };
    }
    ["/usr/bin/curl", "/usr/local/bin/curl", "/bin/curl"]
        .iter()
        .find(|c| sys::access_ok(c, sys::X_OK))
        .map(|c| c.to_string())
}
fn sha_tool() -> Option<String> {
    if let Ok(e) = std::env::var("SAAROS_HEXO_SHA256SUM") {
        return if sys::access_ok(&e, sys::X_OK) {
            Some(e)
        } else {
            None
        };
    }
    ["/usr/bin/sha256sum", "/bin/sha256sum"]
        .iter()
        .find(|c| sys::access_ok(c, sys::X_OK))
        .map(|c| c.to_string())
}
pub fn available() -> bool {
    curl_tool().is_some() && sha_tool().is_some() && sys::access_ok("/bin/sh", sys::X_OK)
}
pub fn busy() -> bool {
    st().job.is_some()
}
pub fn seq() -> i32 {
    st().seq
}
pub fn result() -> i32 {
    st().result
}
/// One line for the UI: the newest GitHub download/verification line or the last update result.
pub fn status() -> String {
    let s = st();
    if s.job.is_some() {
        return if s.msg.is_empty() {
            "Connecting to the HexoShield database on GitHub...".into()
        } else {
            s.msg.clone()
        };
    }
    if s.result == FAIL && !s.msg.is_empty() {
        return s.msg.clone();
    }
    let ok = s.result == OK;
    drop(s);
    if let Some(i) = db_info() {
        return format!(
            "{}atabase v{} - {} signatures - GitHub release",
            if ok { "Up to date. D" } else { "D" },
            i.version,
            thousands(i.sigs)
        );
    }
    if !available() {
        "curl and sha256sum are required to download and verify updates.".into()
    } else {
        "Downloads ClamAV databases and checks size + SHA-256 against the GitHub release manifest.".into()
    }
}

pub struct DbInfo {
    pub version: i64,
    pub sigs: i64,
}
/// Parse the ClamAV-VDB header stored at the beginning of each CVD file.
fn head(path: &str) -> Option<(i64, i64)> {
    let mut b = [0u8; 512];
    let n = File::open(path).ok()?.read(&mut b).ok()?;
    let raw = &b[..n];
    let end = raw.iter().position(|&c| c == 0).unwrap_or(n);
    let text = String::from_utf8_lossy(&raw[..end]);
    let fields: Vec<&str> = text.split(':').collect();
    if fields.len() < 4 || fields[0] != "ClamAV-VDB" {
        return None;
    }
    Some((
        fields[2].trim().parse().ok()?,
        fields[3].trim().parse().ok()?,
    ))
}
/// Version of daily.cvd and total signatures in the three installed databases.
pub fn db_info() -> Option<DbInfo> {
    let dir = engine::db_path();
    let (mut version, mut signatures, mut have_daily) = (0, 0, false);
    for name in ["main", "daily", "bytecode"] {
        for ext in ["cld", "cvd"] {
            if let Some((v, count)) = head(&format!("{}/{}.{}", dir, name, ext)) {
                signatures += count;
                if name == "daily" {
                    version = v;
                    have_daily = true;
                }
                break;
            }
        }
    }
    if have_daily {
        Some(DbInfo {
            version,
            sigs: signatures,
        })
    } else {
        None
    }
}
fn thousands(n: i64) -> String {
    let value = n.to_string();
    let mut out = String::new();
    for (i, ch) in value.chars().enumerate() {
        if i > 0 && (value.len() - i) % 3 == 0 {
            out.push(',');
        }
        out.push(ch);
    }
    out
}

/// 0 started, -1 busy, -2 missing curl/hash tools, -4 system error
const SCRIPT: &str = r#"#!/bin/sh
set -eu
stage="$1"
live="$2"
curl_bin="$3"
sha_bin="$4"
base="https://github.com/SaarthakSood/hexosheild-db/releases/download/db"
manifest="$stage/database-manifest.json"
mkdir -p "$stage"
chmod 700 "$stage"
trap 'rm -rf "$stage"' EXIT HUP INT TERM
echo "Downloading database manifest..."
"$curl_bin" --fail --location --silent --show-error --proto '=https' --proto-redir '=https' --tlsv1.2 --connect-timeout 30 --max-time 1800 --retry 2 --retry-delay 2 --output "$manifest" "$base/database-manifest.json"
grep -Eq '"schema_version"[[:space:]]*:[[:space:]]*1' "$manifest" || { echo "Invalid database manifest schema."; exit 1; }
grep -Eq '"release_tag"[[:space:]]*:[[:space:]]*"db"' "$manifest" || { echo "Unexpected database release tag."; exit 1; }
entry() {
  awk -v key="\"$1\"" '
    index($0,key) { found=1; next }
    found && /"size"[[:space:]]*:/ {
      line=$0; sub(/^[^:]*:[[:space:]]*/,"",line); gsub(/[,[:space:]]/,"",line); size=line; next
    }
    found && /"sha256"[[:space:]]*:/ {
      line=$0; sub(/^[^:]*:[[:space:]]*"/,"",line); sub(/".*$/,"",line); print size " " line; exit
    }
  ' "$manifest"
}
for name in main.cvd daily.cvd bytecode.cvd; do
  values=$(entry "$name")
  set -- $values
  expected_size="$1"
  expected_sha="$2"
  case "$expected_size" in ''|*[!0-9]*) echo "Manifest size missing for $name."; exit 1;; esac
  case "$expected_sha" in ''|*[!0-9a-f]*) echo "Manifest SHA-256 invalid for $name."; exit 1;; esac
  length=$(printf '%s' "$expected_sha" | wc -c | tr -d '[:space:]')
  [ "$length" = 64 ] || { echo "Manifest SHA-256 has the wrong length for $name."; exit 1; }
  echo "Downloading $name..."
  "$curl_bin" --fail --location --silent --show-error --proto '=https' --proto-redir '=https' --tlsv1.2 --connect-timeout 30 --max-time 1800 --retry 2 --retry-delay 2 --output "$stage/$name" "$base/$name"
  actual_size=$(wc -c < "$stage/$name" | tr -d '[:space:]')
  [ "$actual_size" = "$expected_size" ] || { echo "Size verification failed for $name."; exit 1; }
  actual_sha=$("$sha_bin" "$stage/$name" | awk '{print $1}')
  [ "$actual_sha" = "$expected_sha" ] || { echo "SHA-256 verification failed for $name."; exit 1; }
  echo "$name verified."
done
backup="$live.previous.$$"
had_old=0
if [ -d "$live" ]; then mv "$live" "$backup"; had_old=1; fi
if mv "$stage" "$live"; then
  trap - EXIT HUP INT TERM
  if [ "$had_old" -eq 1 ]; then rm -rf "$backup"; fi
else
  if [ "$had_old" -eq 1 ] && [ -d "$backup" ]; then mv "$backup" "$live"; fi
  echo "Could not install the verified database; previous database restored."
  exit 1
fi
echo "All three databases verified and installed."
"#;

/// 0 started, -1 busy, -2 missing curl/hash tools, -4 system error.
pub fn start() -> i32 {
    let mut s = st();
    if s.job.is_some() || engine::busy() {
        return -1;
    }
    let (Some(curl), Some(sha)) = (curl_tool(), sha_tool()) else {
        return -2;
    };
    let Some(live) = engine::user_db_dir() else {
        return -4;
    };
    if live.bytes().any(|b| b < 32 || b == 127) {
        return -4;
    }
    let parent = match std::path::Path::new(&live).parent() {
        Some(p) => p,
        None => return -4,
    };
    if fs::create_dir_all(parent).is_err() {
        return -4;
    }
    let stage = format!("{}.stage.{}", live, std::process::id());
    if fs::remove_dir_all(&stage).is_err() && std::path::Path::new(&stage).exists() {
        return -4;
    }
    let mut fds = [0i32; 2];
    if unsafe { sys::pipe(fds.as_mut_ptr()) } < 0 {
        return -4;
    }
    let (rd, wr) = unsafe { (File::from_raw_fd(fds[0]), OwnedFd::from_raw_fd(fds[1])) };
    let Ok(wr2) = wr.try_clone() else { return -4 };
    let mut cmd = Command::new("/bin/sh");
    cmd.arg("-c")
        .arg(SCRIPT)
        .arg("hexoshield-update")
        .arg(&stage)
        .arg(&live)
        .arg(&curl)
        .arg(&sha)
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
        killed: false,
    });
    s.msg.clear();
    s.result = NONE;
    s.seq += 1;
    0
}

fn take_line(s: &mut State, l: &str) {
    let l = l.trim();
    if l.is_empty() {
        return;
    }
    s.msg = l.chars().take(LINE).collect();
    s.seq += 1;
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
                        if c == b'\n' || c == b'\r' {
                            if !j.partial.is_empty() {
                                lines.push(String::from_utf8_lossy(&j.partial).into_owned());
                                j.partial.clear();
                            }
                        } else if j.partial.len() < LINE * 2 {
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

/// Call every frame; true on the frame an update finished.
pub fn poll() -> bool {
    let mut s = st();
    if s.job.is_none() {
        return false;
    }
    drain(&mut s);
    {
        let j = s.job.as_mut().unwrap();
        if !j.killed && sys::now_secs() - j.t0 > TIMEOUT_S {
            j.killed = true;
            let pid = j.child.id() as i32;
            unsafe {
                sys::kill(-pid, sys::SIGTERM);
                sys::kill(pid, sys::SIGTERM);
            }
        }
    }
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
    let code = status.code();
    let ok = !job.killed && code == Some(0);
    s.result = if ok { OK } else { FAIL };
    s.msg = if ok {
        "GitHub database update completed.".to_string()
    } else if job.killed {
        "Update timed out. Try again later.".to_string()
    } else {
        format!(
            "Update failed (code {}). Check your connection.",
            code.unwrap_or_else(|| status.signal().map_or(-1, |x| -x))
        )
    };
    s.seq += 1;
    drop(s);
    if ok {
        notify(
            "Signatures updated",
            "Verified ClamAV databases were installed.",
        )
    } else {
        notify(
            "Signature update failed",
            "The GitHub database update could not be completed.",
        )
    }
    true
}
