// Tests drafted by the Sarthak33353 MCP free model; fixed by Claude (see HANDOFF "MCP delegation log").
use crate::ffi::*;
use crate::model::*;
use core::ffi::{c_char, CStr};
use std::vec::Vec;
use std::{ptr, vec};

fn raw(pid: i32, state: i32, mem: u32, cpu: u32, name: &str) -> Raw {
    let mut n = [0u8; 32];
    let b = name.as_bytes();
    let l = b.len().min(31);
    n[..l].copy_from_slice(&b[..l]);
    Raw { pid, ppid: 0, state, native: 0, thread: 0, nthr: 1, mem_kib: mem, cpu_ticks: cpu, name: n }
}
fn name_eq(name: &[u8; 32], expected: &str) -> bool {
    let b = expected.as_bytes();
    let l = b.len().min(31);
    &name[..l] == b && (l == 31 || name[l] == 0)
}
fn zrow() -> TmRow { unsafe { core::mem::zeroed() } }
fn zsum() -> TmSummary { unsafe { core::mem::zeroed() } }
fn traw(pid: i32, state: i32, mem: u32, cpu: u32, name: &[u8]) -> TmRaw {
    let mut n = [0u8; 32];
    n[..name.len()].copy_from_slice(name);
    TmRaw { pid, ppid: 0, state, native: 0, thread: 0, nthr: 1, mem_kib: mem, cpu_ticks: cpu, name: n }
}
fn pids(tm: &Tm) -> Vec<i32> { (0..tm.count()).map(|i| tm.row(i).unwrap().pid).collect() }

#[test]
fn cpu_50_percent() {
    let mut tm = Tm::new();
    tm.update(&[raw(1, 1, 100, 1000, "p")], 1000);
    tm.update(&[raw(1, 1, 100, 1050, "p")], 1100);
    assert_eq!(tm.row(0).unwrap().cpu_x10, 500);
}
#[test]
fn cpu_wraparound_cpu_ticks() {
    let mut tm = Tm::new();
    tm.update(&[raw(1, 1, 100, u32::MAX - 10, "p")], 1000);
    tm.update(&[raw(1, 1, 100, 20, "p")], 1100); // delta = 31 ticks over 100
    assert_eq!(tm.row(0).unwrap().cpu_x10, 310);
}
#[test]
fn cpu_wraparound_now() {
    let mut tm = Tm::new();
    tm.update(&[raw(1, 1, 100, 1000, "p")], u32::MAX - 10);
    tm.update(&[raw(1, 1, 100, 1010, "p")], 20); // now delta = 31
    assert_eq!(tm.row(0).unwrap().cpu_x10, 322); // 10*1000/31
}
#[test]
fn cpu_first_sighting_zero() {
    let mut tm = Tm::new();
    tm.update(&[raw(1, 1, 100, 5000, "p")], 1000);
    assert_eq!(tm.row(0).unwrap().cpu_x10, 0);
}
#[test]
fn cpu_delta_now_zero_keeps_previous() {
    let mut tm = Tm::new();
    tm.update(&[raw(1, 1, 100, 1000, "p")], 1000);
    tm.update(&[raw(1, 1, 100, 1050, "p")], 1100);
    assert_eq!(tm.row(0).unwrap().cpu_x10, 500);
    tm.update(&[raw(1, 1, 100, 1200, "p")], 1100);
    assert_eq!(tm.row(0).unwrap().cpu_x10, 500);
}
#[test]
fn cpu_clamped_to_1000() {
    let mut tm = Tm::new();
    tm.update(&[raw(1, 1, 100, 1000, "p")], 1000);
    tm.update(&[raw(1, 1, 100, 5000, "p")], 1100);
    assert_eq!(tm.row(0).unwrap().cpu_x10, 1000);
}
#[test]
fn free_entries_ignored() {
    let mut tm = Tm::new();
    tm.update(&[raw(1, 0, 100, 1000, "f")], 1000);
    assert_eq!(tm.count(), 0);
    assert_eq!(tm.summary().procs, 0);
}
#[test]
fn vanished_pid_forgotten() {
    let mut tm = Tm::new();
    tm.update(&[raw(1, 1, 100, 1000, "a"), raw(2, 1, 200, 1000, "b")], 1000);
    assert_eq!(tm.count(), 2);
    tm.update(&[raw(1, 1, 100, 1100, "a")], 1100);
    assert_eq!(pids(&tm), vec![1]);
    tm.update(&[raw(1, 1, 100, 1100, "a"), raw(2, 1, 200, 9000, "b")], 1200);
    assert_eq!(tm.row(1).unwrap().cpu_x10, 0); // pid 2 came back = first sighting again
}
#[test]
fn sort_pid() {
    let mut tm = Tm::new();
    tm.update(&[raw(3, 1, 1, 0, "c"), raw(1, 1, 1, 0, "a"), raw(2, 1, 1, 0, "b")], 1000);
    assert!(tm.set_sort(0, false));
    assert_eq!(pids(&tm), vec![1, 2, 3]);
    tm.set_sort(0, true);
    assert_eq!(pids(&tm), vec![3, 2, 1]);
}
#[test]
fn sort_name_case_insensitive() {
    let mut tm = Tm::new();
    tm.update(&[raw(3, 1, 1, 0, "Charlie"), raw(1, 1, 1, 0, "alpha"), raw(2, 1, 1, 0, "Beta")], 1000);
    tm.set_sort(1, false);
    assert_eq!(pids(&tm), vec![1, 2, 3]);
    assert!(name_eq(&tm.row(0).unwrap().name, "alpha"));
    tm.set_sort(1, true);
    assert_eq!(pids(&tm), vec![3, 2, 1]);
}
#[test]
fn sort_cpu_with_tie() {
    let mut tm = Tm::new();
    tm.update(&[raw(3, 1, 1, 1000, "c"), raw(1, 1, 1, 2000, "a"), raw(2, 1, 1, 2000, "b")], 1000);
    tm.update(&[raw(3, 1, 1, 1500, "c"), raw(1, 1, 1, 3000, "a"), raw(2, 1, 1, 3000, "b")], 2000);
    tm.set_sort(2, false);
    assert_eq!(pids(&tm), vec![3, 1, 2]); // tie 1,2 by pid ascending
    tm.set_sort(2, true);
    assert_eq!(pids(&tm), vec![1, 2, 3]); // tie still pid ascending
}
#[test]
fn sort_mem() {
    let mut tm = Tm::new();
    tm.update(&[raw(3, 1, 300, 0, "c"), raw(1, 1, 100, 0, "a"), raw(2, 1, 200, 0, "b")], 1000);
    tm.set_sort(3, false);
    assert_eq!(pids(&tm), vec![1, 2, 3]);
    tm.set_sort(3, true);
    assert_eq!(pids(&tm), vec![3, 2, 1]);
}
#[test]
fn sort_state_with_tie() {
    let mut tm = Tm::new();
    tm.update(&[raw(4, 3, 1, 0, "d"), raw(3, 3, 1, 0, "c"), raw(1, 1, 1, 0, "a"), raw(2, 2, 1, 0, "b")], 1000);
    tm.set_sort(4, false);
    assert_eq!(pids(&tm), vec![1, 2, 3, 4]);
    tm.set_sort(4, true);
    assert_eq!(pids(&tm), vec![3, 4, 2, 1]);
}
#[test]
fn filter_name_and_pid() {
    let mut tm = Tm::new();
    tm.update(&[raw(10, 1, 1, 0, "Alpha"), raw(20, 1, 1, 0, "Beta"), raw(30, 1, 1, 0, "Gamma")], 1000);
    tm.set_filter("alp");
    assert_eq!(pids(&tm), vec![10]);
    tm.set_filter("TA");
    assert_eq!(pids(&tm), vec![20]);
    tm.set_filter("A");
    assert_eq!(pids(&tm), vec![10, 20, 30]);
    tm.set_filter("20");
    assert_eq!(pids(&tm), vec![20]);
    tm.set_filter("2");
    assert_eq!(tm.count(), 0); // digits = exact pid, not substring
    tm.set_filter("");
    assert_eq!(tm.count(), 3);
}
#[test]
fn summary_ignores_filter() {
    let mut tm = Tm::new();
    tm.update(&[raw(1, 1, 100, 0, "A"), raw(2, 2, 200, 0, "B"), raw(3, 5, 50, 0, "Z")], 1000);
    tm.set_filter("A");
    assert_eq!(tm.count(), 1);
    let s = tm.summary();
    assert_eq!((s.procs, s.runnable, s.running, s.zombies, s.total_mem_kib), (3, 1, 1, 1, 350));
}
#[test]
fn can_kill_rules() {
    let mut tm = Tm::new();
    tm.update(&[raw(1, 1, 1, 0, "init"), raw(2, 5, 1, 0, "z"), raw(3, 1, 1, 0, "n"), raw(4, 2, 1, 0, "me")], 1000);
    tm.set_self(4);
    assert_eq!(tm.can_kill(999), Err(3));
    assert_eq!(tm.can_kill(0), Err(3)); // not in the table
    assert_eq!(tm.can_kill(1), Ok(()));      // pid 1 is an ordinary process here
    assert_eq!(tm.can_kill(2), Err(4));
    assert_eq!(tm.can_kill(4), Err(4));
    assert_eq!(tm.can_kill(3), Ok(()));
}
#[test]
fn invalid_sort_key() {
    let mut tm = Tm::new();
    assert!(!tm.set_sort(5, false));
    assert!(!tm.set_sort(-1, false));
}
#[test]
fn ffi_null_pointers() {
    unsafe {
        let h = saar_tm_new();
        assert!(!h.is_null());
        let n: *mut TmHandle = ptr::null_mut();
        let mut row = zrow();
        let mut sum = zsum();
        assert_eq!(saar_tm_update(n, ptr::null(), 0, 0), -1);
        assert_eq!(saar_tm_update(h, ptr::null(), 3, 0), -1); // n > 0 with null raw
        assert_eq!(saar_tm_set_sort(n, 0, 0), -1);
        assert_eq!(saar_tm_set_filter(n, ptr::null()), -1);
        assert_eq!(saar_tm_count(n), -1);
        assert_eq!(saar_tm_row(n, 0, &mut row), -1);
        assert_eq!(saar_tm_row(h, 0, ptr::null_mut()), -1);
        assert_eq!(saar_tm_summary(n, &mut sum), -1);
        assert_eq!(saar_tm_summary(h, ptr::null_mut()), -1);
        assert_eq!(saar_tm_set_self(n, 0), -1);
        assert_eq!(saar_tm_can_kill(n, 0), -1);
        assert_eq!(saar_tm_set_filter(h, ptr::null()), 0); // NULL clears
        saar_tm_free(n); // must not crash
        saar_tm_free(h);
    }
}
#[test]
fn ffi_update_zero_ok_and_bad_index() {
    unsafe {
        let h = saar_tm_new();
        assert_eq!(saar_tm_update(h, ptr::null(), 0, 1000), 0);
        let mut row = zrow();
        assert_eq!(saar_tm_row(h, 0, &mut row), -2);
        assert_eq!(saar_tm_set_sort(h, 9, 0), -5);
        saar_tm_free(h);
    }
}
#[test]
fn ffi_roundtrip_and_state_str() {
    unsafe {
        let h = saar_tm_new();
        let raws = [traw(1, 1, 100, 1000, b"proc1"), traw(2, 2, 200, 2000, b"proc2")];
        assert_eq!(saar_tm_update(h, raws.as_ptr(), 2, 1000), 0);
        assert_eq!(saar_tm_count(h), 2);
        let mut row = zrow();
        assert_eq!(saar_tm_row(h, 1, &mut row), 0);
        assert_eq!(row.pid, 2);
        let s = CStr::from_ptr(row.state_str.as_ptr() as *const c_char);
        assert_eq!(s.to_str().unwrap(), "Running");
        assert_eq!(saar_tm_row(h, 0, &mut row), 0);
        assert_eq!(CStr::from_ptr(row.state_str.as_ptr() as *const c_char).to_str().unwrap(), "Runnable");
        let mut sum = zsum();
        assert_eq!(saar_tm_summary(h, &mut sum), 0);
        assert_eq!((sum.procs, sum.total_mem_kib), (2, 300));
        assert_eq!(saar_tm_set_self(h, 2), 0);
        assert_eq!(saar_tm_can_kill(h, 2), -4);
        assert_eq!(saar_tm_can_kill(h, 77), -3);
        let f = b"proc2\0";
        assert_eq!(saar_tm_set_filter(h, f.as_ptr() as *const c_char), 0);
        assert_eq!(saar_tm_count(h), 1);
        saar_tm_free(h);
    }
}
#[test]
fn stress_10k_random_updates_no_panic() {
    let mut tm = Tm::new();
    let mut s: u64 = 0x1234_5678_9abc_def0;
    let mut rnd = || { s ^= s << 13; s ^= s >> 7; s ^= s << 17; s };
    const NAMES: [&str; 10] = ["alpha", "Beta", "GAMMA", "delta", "Epsilon", "Zeta", "Eta", "Theta", "Iota", "Kappa"];
    for _ in 0..10_000 {
        let n = (rnd() % 20) as usize + 1;
        let mut v = Vec::with_capacity(n);
        for _ in 0..n {
            let (pid, st, mem, cpu) = ((rnd() % 1000) as i32 + 1, (rnd() % 8) as i32, rnd() as u32, rnd() as u32);
            v.push(raw(pid, st, mem, cpu, NAMES[(rnd() % 10) as usize]));
        }
        tm.update(&v, rnd() as u32);
        tm.set_sort((rnd() % 5) as i32, rnd() % 2 == 0);
        for i in 0..tm.count() { assert!(tm.row(i).is_some()); }
        let _ = tm.summary();
        let _ = tm.can_kill((rnd() % 1000) as i32);
    }
}
