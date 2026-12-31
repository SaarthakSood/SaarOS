//! Tiny libc surface (declared by hand so the crate needs no external dependency).
use std::ffi::CString;
use std::os::raw::{c_char, c_int};
extern "C" {
    pub fn geteuid() -> u32;
    pub fn pipe(fds: *mut c_int) -> c_int;
    pub fn fcntl(fd: c_int, cmd: c_int, arg: c_int) -> c_int;
    pub fn kill(pid: c_int, sig: c_int) -> c_int;
    pub fn nice(inc: c_int) -> c_int;
    pub fn signal(sig: c_int, handler: usize) -> usize;
    fn access(path: *const c_char, mode: c_int) -> c_int;
}
pub const F_GETFL: c_int = 3;
pub const F_SETFL: c_int = 4;
pub const F_SETFD: c_int = 2;
pub const FD_CLOEXEC: c_int = 1;
pub const O_NONBLOCK: c_int = 0o4000;
pub const SIGTERM: c_int = 15;
pub const SIGPIPE: c_int = 13;
/// O_NOFOLLOW differs between architectures.
#[cfg(any(target_arch = "aarch64", target_arch = "arm"))]
pub const O_NOFOLLOW: i32 = 0o100000;
#[cfg(not(any(target_arch = "aarch64", target_arch = "arm")))]
pub const O_NOFOLLOW: i32 = 0o400000;

pub fn access_ok(path: &str, mode: c_int) -> bool {
    match CString::new(path) {
        Ok(c) => unsafe { access(c.as_ptr(), mode) == 0 },
        Err(_) => false,
    }
}
pub const X_OK: c_int = 1;
pub const R_OK: c_int = 4;
pub const F_OK: c_int = 0;
pub fn euid() -> u32 {
    unsafe { geteuid() }
}

/// Seconds since the Unix epoch.
pub fn now_secs() -> i64 {
    std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_secs() as i64)
        .unwrap_or(0)
}
/// Monotonic milliseconds (first call is ~0).
pub fn now_ms() -> i64 {
    use std::sync::OnceLock;
    use std::time::Instant;
    static T0: OnceLock<Instant> = OnceLock::new();
    T0.get_or_init(Instant::now).elapsed().as_millis() as i64
}
pub fn home_dir() -> String {
    match std::env::var("HOME") {
        Ok(h) if h.starts_with('/') => h,
        _ => "/home/saaros".to_string(),
    }
}

// Desktop notifications: the host notify_post when built for the desktop, a recorder in tests.
#[cfg(feature = "desktop")]
extern "C" {
    fn notify_post(app: *const c_char, title: *const c_char, body: *const c_char);
}
#[cfg(feature = "desktop")]
pub fn notify(title: &str, body: &str) {
    let (a, t, b) = (
        CString::new("HexoShield").unwrap(),
        CString::new(title.replace('\0', " ")).unwrap(),
        CString::new(body.replace('\0', " ")).unwrap(),
    );
    unsafe { notify_post(a.as_ptr(), t.as_ptr(), b.as_ptr()) }
}
#[cfg(not(feature = "desktop"))]
pub static LAST_NOTE: std::sync::Mutex<String> = std::sync::Mutex::new(String::new());
#[cfg(not(feature = "desktop"))]
pub fn notify(title: &str, _body: &str) {
    *LAST_NOTE.lock().unwrap() = title.to_string();
}
