//! GitHub signature updater tests. Uses a fake curl command and real SHA-256 verification.
use hexoshield::{engine, update};
use std::fs;
use std::os::unix::fs::PermissionsExt;
use std::process::Command;

fn write_exec(path: &str, body: &str) {
    fs::write(path, body).unwrap();
    fs::set_permissions(path, fs::Permissions::from_mode(0o755)).unwrap();
}
fn digest(path: &str) -> (u64, String) {
    let size = fs::metadata(path).unwrap().len();
    let out = Command::new("/usr/bin/sha256sum")
        .arg(path)
        .output()
        .unwrap();
    assert!(out.status.success());
    let hash = String::from_utf8(out.stdout)
        .unwrap()
        .split_whitespace()
        .next()
        .unwrap()
        .to_string();
    (size, hash)
}
fn wait_done() {
    for _ in 0..5000 {
        if update::poll() {
            return;
        }
        std::thread::sleep(std::time::Duration::from_millis(10));
    }
    panic!("GitHub update never finished");
}

#[test]
fn github_update_verifies_and_atomically_installs_databases() {
    let root = "/tmp/hx-github-update";
    let fixtures = "/tmp/hx-github-update/fixtures";
    let home = "/tmp/hx-github-update/home";
    let _ = fs::remove_dir_all(root);
    fs::create_dir_all(fixtures).unwrap();
    fs::create_dir_all(home).unwrap();
    std::env::set_var("HOME", home);
    std::env::remove_var("SAAROS_HEXO_DB");
    std::env::set_var("SAAROS_HEXO_SIGDIR", "/tmp/hx-github-update/no-system-db");

    let headers = [
        ("main.cvd", "ClamAV-VDB:18 Dec 2026 12-00 +0000:62:6900000:90:00000000000000000000000000000000:sig:builder:1797595200\n"),
        ("daily.cvd", "ClamAV-VDB:18 Dec 2026 12-00 +0000:27901:1700000:90:00000000000000000000000000000000:sig:builder:1797595200\n"),
        ("bytecode.cvd", "ClamAV-VDB:18 Dec 2026 12-00 +0000:335:80:90:00000000000000000000000000000000:sig:builder:1797595200\n"),
    ];
    for (name, data) in headers {
        fs::write(format!("{}/{}", fixtures, name), data).unwrap();
    }
    let mut manifest = String::from("{\n  \"schema_version\": 1,\n  \"release_tag\": \"db\",\n  \"generated_at\": \"2026-12-18T00:00:00+00:00\",\n  \"files\": {\n");
    for (i, (name, _)) in headers.iter().enumerate() {
        let (size, hash) = digest(&format!("{}/{}", fixtures, name));
        manifest.push_str(&format!(
            "    \"{}\": {{\n      \"size\": {},\n      \"sha256\": \"{}\"\n    }}{}\n",
            name,
            size,
            hash,
            if i == 2 { "" } else { "," }
        ));
    }
    manifest.push_str("  }\n}\n");
    fs::write(format!("{}/database-manifest.json", fixtures), manifest).unwrap();

    let curl = format!("{}/fake-curl.sh", root);
    write_exec(
        &curl,
        r#"#!/bin/sh
set -eu
out=""
url=""
while [ "$#" -gt 0 ]; do
  if [ "$1" = "--output" ]; then out="$2"; shift 2; else url="$1"; shift; fi
done
case "$url" in
  */database-manifest.json) src="$FIXTURE_DIR/database-manifest.json" ;;
  */main.cvd) src="$FIXTURE_DIR/main.cvd" ;;
  */daily.cvd) src="$FIXTURE_DIR/daily.cvd" ;;
  */bytecode.cvd) src="$FIXTURE_DIR/bytecode.cvd" ;;
  *) echo "unexpected URL: $url" >&2; exit 22 ;;
esac
cp "$src" "$out"
"#,
    );
    std::env::set_var("FIXTURE_DIR", fixtures);
    std::env::set_var("SAAROS_HEXO_CURL", &curl);
    std::env::set_var("SAAROS_HEXO_SHA256SUM", "/usr/bin/sha256sum");

    assert!(update::available());
    assert_eq!(update::start(), 0);
    assert_eq!(
        update::start(),
        -1,
        "second update is blocked while one is running"
    );
    wait_done();
    assert_eq!(update::result(), update::OK);
    let db = format!("{}/.hexoshield-db", home);
    for (name, _) in headers {
        assert!(std::path::Path::new(&format!("{}/{}", db, name)).is_file());
    }
    assert_eq!(engine::db_path(), db);
    let info = update::db_info().unwrap();
    assert_eq!(info.version, 27901);
    assert_eq!(info.sigs, 8_600_080);
    assert!(update::status().contains("GitHub release"));

    // A corrupt/mismatched download must fail without replacing the working database.
    let old_main = fs::read(format!("{}/main.cvd", db)).unwrap();
    fs::write(format!("{}/daily.cvd", fixtures), b"corrupted replacement").unwrap();
    assert_eq!(update::start(), 0);
    wait_done();
    assert_eq!(update::result(), update::FAIL);
    assert_eq!(fs::read(format!("{}/main.cvd", db)).unwrap(), old_main);
    assert!(update::status().contains("failed"));

    std::env::remove_var("SAAROS_HEXO_CURL");
    std::env::remove_var("SAAROS_HEXO_SHA256SUM");
    std::env::remove_var("FIXTURE_DIR");
}
