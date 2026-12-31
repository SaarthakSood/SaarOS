use alloc::collections::BTreeMap;
use alloc::string::String;
use alloc::vec::Vec;
use core::cmp::Ordering;

pub struct Raw {
    pub pid: i32,
    pub ppid: i32,
    pub state: i32,
    pub native: u8,
    pub thread: u8,
    pub nthr: u16,
    pub mem_kib: u32,
    pub cpu_ticks: u32,
    pub name: [u8; 32],
}

pub struct Row {
    pub pid: i32,
    pub ppid: i32,
    pub cpu_x10: u32,
    pub mem_kib: u32,
    pub state: i32,
    pub native: u8,
    pub thread: u8,
    pub nthr: u16,
    pub name: [u8; 32],
}

pub struct Summary {
    pub procs: u32,
    pub running: u32,
    pub runnable: u32,
    pub blocked: u32,
    pub sleeping: u32,
    pub zombies: u32,
    pub total_cpu_x10: u32,
    pub total_mem_kib: u64,
}

enum Filter {
    None,
    Pid(i32),
    Name(String),
}

struct Entry {
    pid: i32,
    ppid: i32,
    state: i32,
    native: u8,
    thread: u8,
    nthr: u16,
    mem_kib: u32,
    cpu_ticks: u32,
    cpu_x10: u32,
    last_now: u32,
    name: [u8; 32],
}

pub struct Tm {
    entries: BTreeMap<i32, Entry>,
    rows: Vec<Row>,
    filter: Filter,
    sort_key: i32,
    sort_desc: bool,
    self_pid: i32,
}

impl Default for Tm {
    fn default() -> Self {
        Self::new()
    }
}

impl Tm {
    pub fn new() -> Self {
        Tm {
            entries: BTreeMap::new(),
            rows: Vec::new(),
            filter: Filter::None,
            sort_key: 0,
            sort_desc: false,
            self_pid: 0,
        }
    }

    pub fn update(&mut self, raw: &[Raw], now_ticks: u32) {
        let mut next: BTreeMap<i32, Entry> = BTreeMap::new();

        for r in raw.iter() {
            if r.state == 0 {
                continue;
            }

            let pid = r.pid;
            let cpu_x10 = if let Some(prev) = self.entries.get(&pid) {
                let delta_now = now_ticks.wrapping_sub(prev.last_now);
                if delta_now == 0 {
                    prev.cpu_x10
                } else {
                    let delta_cpu = r.cpu_ticks.wrapping_sub(prev.cpu_ticks);
                    let val = (delta_cpu as u64 * 1000) / delta_now as u64;
                    val.min(1000) as u32
                }
            } else {
                0
            };

            next.insert(
                pid,
                Entry {
                    pid,
                    ppid: r.ppid,
                    state: r.state,
                    native: r.native,
                    thread: r.thread,
                    nthr: r.nthr,
                    mem_kib: r.mem_kib,
                    cpu_ticks: r.cpu_ticks,
                    cpu_x10,
                    last_now: now_ticks,
                    name: r.name,
                },
            );
        }

        self.entries = next;
        self.rebuild_rows();
    }

    pub fn set_sort(&mut self, key: i32, desc: bool) -> bool {
        if !(0..=4).contains(&key) {
            return false;
        }
        self.sort_key = key;
        self.sort_desc = desc;
        self.rebuild_rows();
        true
    }

    pub fn set_filter(&mut self, f: &str) {
        if f.is_empty() {
            self.filter = Filter::None;
        } else if f.bytes().all(|b| b.is_ascii_digit()) {
            match f.parse::<i32>() {
                Ok(pid) => self.filter = Filter::Pid(pid),
                Err(_) => self.filter = Filter::Name(String::from(f)),
            }
        } else {
            self.filter = Filter::Name(String::from(f));
        }
        self.rebuild_rows();
    }

    pub fn count(&self) -> usize {
        self.rows.len()
    }

    pub fn row(&self, i: usize) -> Option<&Row> {
        self.rows.get(i)
    }

    pub fn summary(&self) -> Summary {
        let mut s = Summary { procs: 0, running: 0, runnable: 0, blocked: 0, sleeping: 0, zombies: 0, total_cpu_x10: 0, total_mem_kib: 0 };
        for entry in self.entries.values() {
            s.procs = s.procs.saturating_add(1);
            match entry.state {
                1 => s.runnable = s.runnable.saturating_add(1),
                2 => s.running = s.running.saturating_add(1),
                3 => s.blocked = s.blocked.saturating_add(1),
                4 => s.sleeping = s.sleeping.saturating_add(1),
                5 => s.zombies = s.zombies.saturating_add(1),
                _ => {}
            }
            s.total_cpu_x10 = s.total_cpu_x10.saturating_add(entry.cpu_x10);
            s.total_mem_kib = s.total_mem_kib.saturating_add(u64::from(entry.mem_kib));
        }
        s
    }

    pub fn set_self(&mut self, pid: i32) {
        self.self_pid = pid;
    }

    pub fn can_kill(&self, pid: i32) -> Result<(), i32> {
        let e = match self.entries.get(&pid) {
            Some(e) => e,
            None => return Err(3),
        };
        if pid <= 0 || pid == self.self_pid || e.state == 5 {   // pid 1 is an ordinary process in SaarOS (the first desktop app gets it)
            return Err(4);
        }
        Ok(())
    }

    fn rebuild_rows(&mut self) {
        let mut rows: Vec<Row> = Vec::with_capacity(self.entries.len());
        for entry in self.entries.values() {
            if self.matches_filter(entry) {
                rows.push(Row {
                    pid: entry.pid,
                    ppid: entry.ppid,
                    cpu_x10: entry.cpu_x10,
                    mem_kib: entry.mem_kib,
                    state: entry.state,
                    native: entry.native,
                    thread: entry.thread,
                    nthr: entry.nthr,
                    name: entry.name,
                });
            }
        }
        let (key, desc) = (self.sort_key, self.sort_desc);
        rows.sort_by(|a, b| cmp_rows(a, b, key, desc));
        self.rows = rows;
    }

    fn matches_filter(&self, entry: &Entry) -> bool {
        match &self.filter {
            Filter::None => true,
            Filter::Pid(pid) => entry.pid == *pid,
            Filter::Name(needle) => contains_ci(&entry.name, needle.as_bytes()),
        }
    }
}

fn cmp_rows(a: &Row, b: &Row, key: i32, desc: bool) -> Ordering {
    let ord = match key {
        0 => a.pid.cmp(&b.pid),
        1 => name_cmp_ci(&a.name, &b.name),
        2 => a.cpu_x10.cmp(&b.cpu_x10),
        3 => a.mem_kib.cmp(&b.mem_kib),
        4 => a.state.cmp(&b.state),
        _ => Ordering::Equal,
    };
    match ord {
        Ordering::Equal => a.pid.cmp(&b.pid),
        other => if desc { other.reverse() } else { other },
    }
}

fn name_cmp_ci(a: &[u8; 32], b: &[u8; 32]) -> Ordering {
    for i in 0..32 {
        let x = a[i].to_ascii_lowercase();
        let y = b[i].to_ascii_lowercase();
        match x.cmp(&y) {
            Ordering::Equal => continue,
            other => return other,
        }
    }
    Ordering::Equal
}

fn contains_ci(haystack: &[u8; 32], needle: &[u8]) -> bool {
    if needle.is_empty() {
        return true;
    }
    let n_len = needle.len();
    if n_len > 32 {
        return false;
    }
    let mut h = [0u8; 32];
    for i in 0..32 {
        h[i] = haystack[i].to_ascii_lowercase();
    }
    let mut i = 0usize;
    while i + n_len <= 32 {
        let mut j = 0usize;
        while j < n_len {
            if h[i + j] != needle[j].to_ascii_lowercase() {
                break;
            }
            j += 1;
        }
        if j == n_len {
            return true;
        }
        i += 1;
    }
    false
}
