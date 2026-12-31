//! Engine + quarantine tests (no root, no real scanner needed; real ClamAV is used when installed).
use hexoshield::{engine, quar, sys};
use std::fs;
use std::os::unix::fs::{symlink, PermissionsExt};
use std::sync::Mutex;
static LOCK: Mutex<()> = Mutex::new(());
fn wr(p: &str, s: &str, mode: u32) {
    fs::write(p, s).unwrap();
    fs::set_permissions(p, fs::Permissions::from_mode(mode)).unwrap();
}
fn wait_done() {
    for _ in 0..3000 {
        if !engine::busy() {
            return;
        }
        if engine::poll() {
            return;
        }
        std::thread::sleep(std::time::Duration::from_millis(10));
    }
}
fn run(script: &str, target: &str) -> i32 {
    wr("/tmp/hxr_eng.sh", script, 0o755);
    std::env::set_var("SAAROS_HEXO_ENGINE", "/tmp/hxr_eng.sh");
    let r = engine::scan_start(target);
    if r == 0 {
        wait_done();
    }
    r
}

#[test]
fn engine_paths_and_results() {
    let _g = LOCK.lock().unwrap();
    let _ = fs::remove_dir_all("/tmp/hxr");
    fs::create_dir_all("/tmp/hxr/dir with space").unwrap();
    wr("/tmp/hxr/dir with space/a.txt", "hello", 0o644);
    std::env::set_var("SAAROS_HEXO_HISTORY", "/tmp/hxr/hist.tsv");
    // The engine history cache is process-global and Rust tests share it. Compare
    // the scans added by this test instead of assuming no earlier test used it.
    let history_before = engine::hist_count();
    assert!(
        engine::path_ok("/tmp") && engine::path_ok("/tmp/hxr/dir with space/a.txt"),
        "absolute existing dir/file accepted"
    );
    for bad in ["tmp", "", "/nonexistent/zz", "/tmp/a\nb", "/tmp/\x01"] {
        assert!(!engine::path_ok(bad), "refused: {:?}", bad);
    }
    assert!(
        !engine::path_ok(&format!("/{}", "a".repeat(598))),
        "over-long path refused"
    );
    std::env::set_var("SAAROS_HEXO_ENGINE", "/nonexistent/clamscan");
    assert!(
        engine::engine().is_none() && engine::scan_start("/tmp") == -2,
        "missing engine -> -2"
    );
    assert_eq!(
        run("#!/bin/sh\nexit 0\n", "/nonexistent"),
        -3,
        "bad path -> -3"
    );
    assert_eq!(
        run(
            "#!/bin/sh\necho \"$@\" > /tmp/hxr/args\nexit 0\n",
            "/tmp/hxr/dir with space"
        ),
        0
    );
    let h = engine::hist(0).unwrap();
    assert!(
        h.result == engine::CLEAN && h.threats == 0,
        "exit 0 -> clean + history"
    );
    assert_eq!(
        fs::read_to_string("/tmp/hxr/args").unwrap(),
        "--recursive --infected --no-summary /tmp/hxr/dir with space\n",
        "argv exact, path is ONE argument"
    );
    assert_eq!(run("#!/bin/sh\necho '/x/eicar.com: Win.Test.EICAR_HDB-1 FOUND'\necho '/x/b: Other FOUND'\nexit 1\n", "/tmp"), 0);
    let h = engine::hist(0).unwrap();
    assert!(
        h.result == engine::DETECTED && h.threats == 2,
        "exit 1 + 2 FOUND -> detected, 2"
    );
    assert!(
        engine::first_threat().starts_with("/x/eicar.com"),
        "first threat recorded"
    );
    assert!(
        sys::LAST_NOTE.lock().unwrap().as_str() == "Threat detected",
        "notification posted"
    );
    assert_eq!(run("#!/bin/sh\necho oops\nexit 2\n", "/tmp"), 0);
    assert_eq!(
        engine::hist(0).unwrap().result,
        engine::ERROR,
        "exit 2 -> error"
    );
    assert_eq!(run("#!/bin/sh\nexit 139\n", "/tmp"), 0);
    assert_eq!(
        engine::hist(0).unwrap().result,
        engine::ERROR,
        "exit 139 -> error"
    );
    assert_eq!(run("#!/bin/sh\nkill -9 $$\n", "/tmp"), 0);
    assert_eq!(
        engine::hist(0).unwrap().result,
        engine::ERROR,
        "killed scanner -> error"
    );
    wr("/tmp/hxr_eng.sh", "#!/bin/sh\nsleep 30\n", 0o755);
    assert_eq!(engine::scan_start("/tmp"), 0);
    assert!(
        engine::busy() && engine::scan_start("/tmp") == -1,
        "second start while busy -> -1"
    );
    engine::scan_stop();
    wait_done();
    assert!(
        !engine::busy() && engine::hist(0).unwrap().result == engine::STOPPED,
        "stop -> stopped, not busy"
    );
    assert_eq!(
        engine::hist_count(),
        history_before + 6,
        "history records all 6 scans from this test"
    );
    assert_eq!(
        fs::read_to_string("/tmp/hxr/hist.tsv")
            .unwrap()
            .lines()
            .count(),
        history_before + 6,
        "history file written"
    );
    wr(
        "/tmp/hxr_eng.sh",
        "#!/bin/sh\nhead -c 3000 /dev/zero | tr '\\0' 'A'\nprintf '\\nlast FOUND'\nexit 1\n",
        0o755,
    );
    assert_eq!(engine::scan_start("/tmp"), 0);
    wait_done();
    assert!(
        engine::threats() == 1 && engine::log_count() >= 2,
        "3000-char line truncated; final line without newline parsed"
    );
    assert!(
        engine::log_lines().iter().all(|l| l.len() < engine::LINE),
        "no log line exceeds the limit"
    );
    // real ClamAV (skipped when absent)
    if sys::access_ok("/usr/bin/clamscan", sys::X_OK) {
        std::env::set_var("SAAROS_HEXO_ENGINE", "/usr/bin/clamscan");
        fs::create_dir_all("/tmp/hxr/db").unwrap();
        fs::create_dir_all("/tmp/hxr/scan").unwrap();
        wr(
            "/tmp/hxr/db/test.hdb",
            "44d88612fea8a8f36de82e1278abb02f:68:HexoTest.EICAR\n",
            0o644,
        );
        wr(
            "/tmp/hxr/scan/eicar.com",
            "X5O!P%@AP[4\\PZX54(P^)7CC)7}$EICAR-STANDARD-ANTIVIRUS-TEST-FILE!$H+H*",
            0o644,
        );
        wr("/tmp/hxr/scan/clean.txt", "just text\n", 0o644);
        std::env::set_var("SAAROS_HEXO_DB", "/tmp/hxr/db");
        assert_eq!(engine::scan_start("/tmp/hxr/scan"), 0);
        wait_done();
        let h = engine::hist(0).unwrap();
        assert!(
            h.result == engine::DETECTED
                && h.threats == 1
                && engine::first_threat().contains("eicar.com")
                && !engine::first_threat().contains("clean.txt"),
            "REAL ClamAV detects EICAR only"
        );
        assert!(
            fs::metadata("/tmp/hxr/scan/eicar.com").is_ok(),
            "flagged file untouched by a scan"
        );
        assert_eq!(
            engine::signature_age_days(),
            0,
            "custom DB dir counts as fresh"
        );
        std::env::remove_var("SAAROS_HEXO_DB"); // do not leak into the other tests (they share one process)
    } else {
        eprintln!("SKIP real clamscan not installed");
    }
}

#[test]
fn quarantine_rules() {
    let _g = LOCK.lock().unwrap();
    let _ = fs::remove_dir_all("/tmp/hxq");
    fs::create_dir_all("/tmp/hxq/home/sub").unwrap();
    fs::create_dir_all("/tmp/hxq/q_real").unwrap();
    std::env::set_var("HOME", "/tmp/hxq/home");
    std::env::set_var("SAAROS_HEXO_QDIR", "/tmp/hxq/q");
    quar::forget();
    wr("/tmp/hxq/home/a.bin", "EVIL-A", 0o755);
    assert_eq!(quar::count(), 0);
    quar::add("/tmp/hxq/home/a.bin", "Test.Sig").unwrap();
    assert!(
        fs::metadata("/tmp/hxq/home/a.bin").is_err(),
        "original is gone"
    );
    let e = quar::get(0).unwrap();
    assert!(
        quar::count() == 1 && e.threat == "Test.Sig" && e.size == 6,
        "recorded"
    );
    let qf = format!("/tmp/hxq/q/{}.q", e.id);
    use std::os::unix::fs::MetadataExt;
    assert_eq!(
        fs::metadata(&qf).unwrap().mode() & 0o777,
        0,
        "stored copy has mode 000"
    );
    assert_eq!(
        fs::metadata("/tmp/hxq/q").unwrap().mode() & 0o777,
        0o700,
        "quarantine folder is 0700"
    );
    assert!(
        fs::metadata("/tmp/hxq/q/index.tsv.tmp").is_err(),
        "no stray temp index"
    );
    quar::forget();
    assert_eq!(quar::count(), 1, "survives a reload from index.tsv");
    let id = quar::get(0).unwrap().id;
    wr("/tmp/hxq/home/a.bin", "OTHER", 0o644);
    assert!(
        quar::restore(id).is_err() && fs::read_to_string("/tmp/hxq/home/a.bin").unwrap() == "OTHER",
        "restore refuses to overwrite"
    );
    fs::remove_file("/tmp/hxq/home/a.bin").unwrap();
    quar::restore(id).unwrap();
    assert_eq!(
        fs::read_to_string("/tmp/hxq/home/a.bin").unwrap(),
        "EVIL-A",
        "restore brings the content back"
    );
    assert_eq!(
        fs::metadata("/tmp/hxq/home/a.bin").unwrap().mode() & 0o777,
        0o755,
        "restore keeps the original mode"
    );
    assert!(
        quar::count() == 0 && fs::metadata(&qf).is_err(),
        "restore empties the quarantine"
    );
    wr("/tmp/hxq/home/b.bin", "BBB", 0o644);
    quar::add("/tmp/hxq/home/b.bin", "").unwrap();
    assert_eq!(
        quar::get(0).unwrap().threat,
        "Unknown",
        "empty threat name -> Unknown"
    );
    let id = quar::get(0).unwrap().id;
    let qf = format!("/tmp/hxq/q/{}.q", id);
    quar::delete(id).unwrap();
    assert!(
        quar::count() == 0 && fs::metadata(&qf).is_err(),
        "delete removes copy and entry"
    );
    assert!(quar::delete(id).is_err(), "unknown id fails");
    symlink("/tmp/hxq/home/a.bin", "/tmp/hxq/home/link").unwrap();
    assert!(
        quar::add("/tmp/hxq/home/link", "x").is_err()
            && fs::metadata("/tmp/hxq/home/a.bin").is_ok(),
        "symlink refused, target untouched"
    );
    assert!(
        quar::add("/tmp/hxq/home/sub", "x").is_err(),
        "directory refused"
    );
    assert!(
        quar::add("/tmp/hxq/home/nope", "x").is_err(),
        "missing file refused"
    );
    assert!(
        quar::add("relative/file", "x").is_err(),
        "relative path refused"
    );
    assert!(
        quar::add("/tmp/hxq/home/we\tird", "x").is_err(),
        "control character refused"
    );
    fs::hard_link("/tmp/hxq/home/a.bin", "/tmp/hxq/home/hard").unwrap();
    assert!(
        quar::add("/tmp/hxq/home/a.bin", "x").is_err()
            && fs::metadata("/tmp/hxq/home/a.bin").is_ok(),
        "hard-linked file refused"
    );
    fs::remove_file("/tmp/hxq/home/hard").unwrap();
    wr("/tmp/hxq/home/c.bin", "C", 0o644);
    quar::add("/tmp/hxq/home/c.bin", "x").unwrap();
    assert!(
        quar::add("/tmp/hxq/q/index.tsv", "x").is_err(),
        "files inside the quarantine folder refused"
    );
    let cid = quar::get(0).unwrap().id;
    fs::remove_dir_all("/tmp/hxq/home").unwrap();
    assert!(
        quar::restore(cid).is_err() && quar::count() == 1,
        "restore into a vanished folder fails, entry kept"
    );
    fs::create_dir_all("/tmp/hxq/home").unwrap();
    quar::restore(cid).unwrap();
    std::env::set_var("SAAROS_HEXO_QDIR", "/tmp/hxq/q_link");
    symlink("/tmp/hxq/q_real", "/tmp/hxq/q_link").unwrap();
    quar::forget();
    wr("/tmp/hxq/home/d.bin", "D", 0o644);
    assert!(
        quar::add("/tmp/hxq/home/d.bin", "x").is_err()
            && fs::metadata("/tmp/hxq/home/d.bin").is_ok(),
        "symlinked quarantine folder refused, file kept"
    );
    std::env::set_var("SAAROS_HEXO_QDIR", "/proc/hxq_nope");
    quar::forget();
    assert!(
        quar::add("/tmp/hxq/home/d.bin", "x").is_err()
            && fs::metadata("/tmp/hxq/home/d.bin").is_ok(),
        "unwritable quarantine location: file kept"
    );
}

#[test]
fn exclusions() {
    let _g = LOCK.lock().unwrap();
    let _ = fs::remove_dir_all("/tmp/hxe");
    fs::create_dir_all("/tmp/hxe/a.b [x]/sub").unwrap();
    wr("/tmp/hxe/f.txt", "x", 0o644);
    std::env::set_var("SAAROS_HEXO_HISTORY", "/tmp/hxe/hist.tsv");
    std::env::set_var("SAAROS_HEXO_EXCL", "/tmp/hxe/excl");
    assert!(engine::excl_list().is_empty(), "no file -> no exclusions");
    assert!(
        engine::excl_add("/").is_err()
            && engine::excl_add("/nonexistent/q").is_err()
            && engine::excl_add("rel").is_err(),
        "root, missing and relative refused"
    );
    engine::excl_add("/tmp/hxe/a.b [x]/").unwrap();
    engine::excl_add("/tmp/hxe/f.txt").unwrap();
    assert!(
        engine::excl_add("/tmp/hxe/f.txt").is_err(),
        "duplicate refused"
    );
    assert_eq!(
        engine::excl_list(),
        vec!["/tmp/hxe/a.b [x]".to_string(), "/tmp/hxe/f.txt".to_string()],
        "trailing slash trimmed, order kept"
    );
    assert_eq!(
        run(
            "#!/bin/sh\nfor a in \"$@\"; do echo \"$a\"; done > /tmp/hxe/args\nexit 0\n",
            "/tmp/hxe"
        ),
        0
    );
    let a = fs::read_to_string("/tmp/hxe/args").unwrap();
    assert!(
        a.contains("--exclude-dir=^/tmp/hxe/a\\.b \\[x\\](/.*)?$\n"),
        "folder -> escaped exclude-dir regex, got {:?}",
        a
    );
    assert!(
        a.contains("--exclude=^/tmp/hxe/f\\.txt$\n"),
        "file -> exact exclude regex, got {:?}",
        a
    );
    assert!(
        a.ends_with("/tmp/hxe\n"),
        "scan path stays the last argument"
    );
    assert!(
        engine::log_lines()
            .iter()
            .any(|l| l.starts_with("2 excluded paths are skipped")),
        "log tells that exclusions are active"
    );
    fs::write(
        "/tmp/hxe/excl",
        "relative\n/\n/tmp/hxe/f.txt\n/tmp/hxe/f.txt\n/tmp/x\x01y\n",
    )
    .unwrap();
    assert_eq!(
        engine::excl_list(),
        vec!["/tmp/hxe/f.txt".to_string()],
        "hand-edited file: junk, root, duplicates and control chars dropped"
    );
    assert!(
        engine::excl_remove(0) && engine::excl_list().is_empty() && !engine::excl_remove(0),
        "remove works, out of range refused"
    );
    for i in 0..engine::EXCL_MAX {
        fs::create_dir_all(format!("/tmp/hxe/d{}", i)).unwrap();
        engine::excl_add(&format!("/tmp/hxe/d{}", i)).unwrap();
    }
    fs::create_dir_all("/tmp/hxe/over").unwrap();
    assert!(engine::excl_add("/tmp/hxe/over").is_err(), "limit enforced");
    fs::remove_file("/tmp/hxe/excl").unwrap();
    assert_eq!(
        run(
            "#!/bin/sh\necho \"$@\" > /tmp/hxe/args\nexit 0\n",
            "/tmp/hxe"
        ),
        0
    );
    assert_eq!(
        fs::read_to_string("/tmp/hxe/args").unwrap(),
        "--recursive --infected --no-summary /tmp/hxe\n",
        "no exclusions -> argv unchanged"
    );
}
