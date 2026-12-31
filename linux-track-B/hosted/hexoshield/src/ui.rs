//! The HexoShield window: nav rail (Overview, Scan, Protection, Threats, Quarantine, Logs, Settings), status card with ring, amber primary
//! action, activity feed, protection layers with chips, splash screen, faint hexagon watermark, folder picker, preferences + scheduled scan,
//! quarantine with confirm dialog. Ported from the PDF "HexoShield Visual system". Statuses are TRUTHFUL: a layer that does not exist is shown Inactive.
#![allow(dead_code)]
use crate::gfx::{self, FACE_BODY, FACE_BOLD, FACE_LARGE};
use crate::{engine, quar, sys, update};
use std::cell::RefCell;
use std::fs;

const fn rgb(r: u32, g: u32, b: u32) -> u32 {
    (r << 16) | (g << 8) | b
}
const H_WARN: u32 = rgb(0xC9, 0x8B, 0x35); // fixed semantic amber (attention); the brand accent is theme-driven below
const H_WARNHI: u32 = rgb(0xDB, 0xA2, 0x4F);
// Theme tokens from the desktop's OKLCH engine (gui_accent: 0 accent, 1 on-accent, 2 light accent, 5.. dark surfaces tinted by the wallpaper hue).
fn h_bg() -> u32 {
    gfx::tok(10)
}
fn h_rail() -> u32 {
    mix(gfx::tok(10), gfx::tok(5), 50)
}
fn h_surf() -> u32 {
    gfx::tok(5)
}
fn h_surf2() -> u32 {
    gfx::tok(6)
}
fn h_surf3() -> u32 {
    gfx::tok(7)
}
fn h_border() -> u32 {
    gfx::tok(9)
}
fn h_text() -> u32 {
    gfx::tok(11)
}
fn h_muted() -> u32 {
    gfx::tok(12)
}
fn h_dim() -> u32 {
    gfx::tok(13)
}
fn h_amber() -> u32 {
    gfx::tok(0)
} // brand accent (name kept from the old amber design)
fn h_amberhi() -> u32 {
    gfx::tok(2)
}
fn h_ink() -> u32 {
    gfx::tok(1)
}
const H_GREEN: u32 = rgb(0x62, 0xB9, 0x6E);
const H_GREENBG: u32 = rgb(0x1B, 0x2C, 0x20);
const H_RED: u32 = rgb(0xEF, 0x77, 0x77);
const H_REDBG: u32 = rgb(0x34, 0x1E, 0x20);

const RAIL_W: i32 = 196;
const PAD: i32 = 24;
const HEAD_H: i32 = 84;
const NAVH: i32 = 34;
const P_OVERVIEW: usize = 0;
const P_SCAN: usize = 1;
const P_PROT: usize = 2;
const P_THREATS: usize = 3;
const P_QUAR: usize = 4;
const P_LOGS: usize = 5;
const P_SET: usize = 6;
const NPAGE: usize = 7;
const P_PICK: usize = 7; // folder picker: reached from Scan, not in the nav rail
const PAGE_NAME: [&str; NPAGE] = [
    "Overview",
    "Scan",
    "Protection",
    "Threats",
    "Quarantine",
    "Logs",
    "Settings",
];
const CHIP_NAME: [&str; 4] = ["Home", "Downloads", "Mounted disks", "Whole system"];
const HT_NAV: i32 = 0;
const HT_QUICK: i32 = 10;
const HT_CHOOSE: i32 = 11;
const HT_START: i32 = 12;
const HT_STOP: i32 = 13;
const HT_FIELD: i32 = 14;
const HT_CHIP: i32 = 20;
const HT_SCHED: i32 = 30;
const HT_SPL: i32 = 33;
const HT_PICKUP: i32 = 35;
const HT_PICKGO: i32 = 36;
const HT_PICKX: i32 = 37;
const HT_BROWSE: i32 = 38;
const HT_UPD: i32 = 39;
const HT_ROW: i32 = 50;
const HT_XADD: i32 = 240;
const HT_XDEL: i32 = 250;
const XSHOW: usize = 3;
const HT_QADD: i32 = 100;
const HT_QREST: i32 = 140;
const HT_QDEL: i32 = 180;
const HT_YES: i32 = 220;
const HT_NO: i32 = 221;
const HT_NONE: i32 = -1;
const CK_ACTIVE: i32 = 0;
const CK_ON: i32 = 1;
const CK_ATTN: i32 = 2;
const CK_INACTIVE: i32 = 3;
const CK_DISABLED: i32 = 4;
const SPLASH_MIN_MS: i64 = 3200; // minimum splash time; raise it when more start-up work is added
const WM_PCT: i32 = 30; // watermark strength in %
const HERO: &[u8] = include_bytes!("../assets/hexo_hero.jpg");
const HERO_W: i32 = 340;
const HERO_H: i32 = 371;

fn mix(a: u32, b: u32, pct: i32) -> u32 {
    let ch = |s: u32| -> u32 {
        let (x, y) = (((a >> s) & 255) as i32, ((b >> s) & 255) as i32);
        (((x * (100 - pct) + y * pct) / 100) as u32) << s
    };
    ch(16) | ch(8) | ch(0)
}
fn ellipsize(s: &str, maxw: i32, face: i32) -> String {
    if gfx::text_w(s, face) <= maxw {
        return s.to_string();
    }
    let mut v: Vec<char> = s.chars().collect();
    while v.len() > 1 {
        v.pop();
        let t: String = v.iter().collect();
        if gfx::text_w(&t, face) + gfx::text_w("...", face) <= maxw {
            return t + "...";
        }
    }
    "...".to_string()
}
fn ago(t: i64) -> String {
    let s = (sys::now_secs() - t).max(0);
    if s < 60 {
        "Just now".into()
    } else if s < 3600 {
        format!("{}m ago", s / 60)
    } else if s < 86400 {
        format!("{}h ago", s / 3600)
    } else {
        format!("{}d ago", s / 86400)
    }
}
fn fmt_size(n: u64) -> String {
    if n < 1024 {
        format!("{} B", n)
    } else if n < 1 << 20 {
        format!("{:.1} KB", n as f64 / 1024.0)
    } else {
        format!("{:.1} MB", n as f64 / 1048576.0)
    }
}
fn result_word(r: i32) -> &'static str {
    match r {
        engine::CLEAN => "Clean",
        engine::DETECTED => "Threats found",
        engine::STOPPED => "Stopped",
        _ => "Scan error",
    }
}
fn result_col(r: i32) -> u32 {
    match r {
        engine::CLEAN => H_GREEN,
        engine::DETECTED => H_RED,
        _ => h_amber(),
    }
}
fn plural(n: i32) -> &'static str {
    if n == 1 {
        ""
    } else {
        "s"
    }
}
fn basename(p: &str) -> &str {
    p.rsplit('/').next().unwrap_or(p)
}
fn fw_ok() -> bool {
    sys::access_ok("/etc/nftables.conf", sys::R_OK)
}
fn integ_ok() -> bool {
    sys::access_ok("/usr/local/sbin/saaros-integrity", sys::X_OK)
}
fn chip_path(c: usize) -> String {
    match c {
        0 => sys::home_dir(),
        1 => format!("{}/Downloads", sys::home_dir()),
        2 => std::env::var("SAAROS_HEXO_DISKS").unwrap_or_else(|_| "/run/saaros-ro".into()),
        _ => "/".into(),
    }
}
/// "path: Signature FOUND" -> (path, signature)
fn parse_found(l: &str) -> Option<(String, String)> {
    let body = l.strip_suffix(" FOUND")?;
    match body.rfind(": ") {
        Some(p) => Some((body[..p].to_string(), body[p + 2..].to_string())),
        None => Some((body.to_string(), "Unknown".into())),
    }
}
fn card(x: i32, y: i32, w: i32, h: i32) {
    gfx::rrect(x, y, w, h, 14, h_surf(), 238);
    gfx::ring(x, y, w, h, 14, 1, h_border());
}
fn chip(xr: i32, y: i32, t: &str, kind: i32) -> i32 {
    let w = gfx::text_w(t, FACE_BODY) + 22;
    let x = xr - w;
    let (fg, bg, rg) = match kind {
        CK_ACTIVE => (H_GREEN, H_GREENBG, mix(H_GREENBG, H_GREEN, 40)),
        CK_ON => (H_GREEN, h_surf(), H_GREEN),
        CK_ATTN => (H_WARNHI, h_surf(), H_WARN),
        CK_INACTIVE => (h_muted(), h_surf(), h_surf3()),
        _ => (h_dim(), h_surf2(), h_surf2()),
    };
    gfx::rrect(x, y, w, 24, 12, bg, 255);
    gfx::ring(x, y, w, 24, 12, 1, rg);
    gfx::text(x + 11, y + 3, t, fg, FACE_BODY);
    w
}
fn shield(x: i32, y: i32, c: u32) {
    let px = [17, 31, 29, 17, 5, 3];
    let py = [2, 8, 25, 35, 25, 8];
    for i in 0..6 {
        let j = (i + 1) % 6;
        gfx::line(x + px[i], y + py[i], x + px[j], y + py[j], c);
        gfx::line(x + px[i] + 1, y + py[i], x + px[j] + 1, y + py[j], c);
    }
    for (a, b, c2, d) in [
        (10, 18, 15, 23),
        (10, 19, 15, 24),
        (15, 23, 24, 13),
        (15, 24, 24, 14),
    ] {
        gfx::line(x + a, y + b, x + c2, y + d, H_GREEN);
    }
}
fn empty_state(x: i32, y: i32, w: i32, h: i32, t: &str, s: &str) {
    card(x, y, w, h);
    let (tw, sw) = (gfx::text_w(t, FACE_BOLD), gfx::text_w(s, FACE_BODY));
    gfx::text(x + (w - tw) / 2, y + h / 2 - 20, t, h_text(), FACE_BOLD);
    gfx::text(x + (w - sw) / 2, y + h / 2 + 4, s, h_dim(), FACE_BODY);
}
fn metric(x: i32, y: i32, w: i32, title: &str, val: &str, det: &str, vc: u32) {
    card(x, y, w, 96);
    gfx::text(x + 16, y + 12, title, h_muted(), FACE_BODY);
    gfx::text(
        x + 16,
        y + 34,
        &ellipsize(val, w - 32, FACE_LARGE),
        vc,
        FACE_LARGE,
    );
    gfx::text(
        x + 16,
        y + 68,
        &ellipsize(det, w - 32, FACE_BODY),
        h_dim(),
        FACE_BODY,
    );
}
fn note_card(x: i32, y: i32, w: i32) {
    gfx::rrect(x, y, w, 96, 14, h_surf(), 255);
    gfx::ring(x, y, w, 96, 14, 1, mix(h_border(), h_amber(), 60));
    gfx::text(
        x + 20,
        y + 14,
        "Quarantine is opt-in",
        h_amber(),
        FACE_LARGE,
    );
    gfx::text(
        x + 20,
        y + 50,
        "Scans never change or remove files.",
        h_muted(),
        FACE_BODY,
    );
    gfx::text(
        x + 20,
        y + 70,
        "A detected file moves to quarantine only after you confirm, and you can restore it.",
        h_muted(),
        FACE_BODY,
    );
}
struct Lay {
    name: &'static str,
    desc: &'static str,
    label: String,
    kind: i32,
}
fn layers() -> Vec<Lay> {
    let eng = engine::engine().is_some();
    let age = engine::signature_age_days();
    let root = sys::euid() == 0;
    let (fw, ig) = (fw_ok(), integ_ok());
    let qn = quar::count();
    vec![
        Lay {
            name: "On-demand scanning",
            desc: "ClamAV scans the folder you choose",
            label: if eng { "On" } else { "Missing" }.into(),
            kind: if eng { CK_ON } else { CK_ATTN },
        },
        Lay {
            name: "Signature database",
            desc: "ClamAV definitions",
            label: if age < 0 {
                "Missing"
            } else if age > 14 {
                "Old"
            } else {
                "Up to date"
            }
            .into(),
            kind: if age < 0 || age > 14 { CK_ATTN } else { CK_ON },
        },
        Lay {
            name: "Unprivileged desktop",
            desc: "Desktop runs as the saaros user",
            label: if root { "Root" } else { "On" }.into(),
            kind: if root { CK_ATTN } else { CK_ON },
        },
        Lay {
            name: "Inbound firewall",
            desc: "nftables: no inbound connections",
            label: if fw { "On" } else { "Off" }.into(),
            kind: if fw { CK_ON } else { CK_ATTN },
        },
        Lay {
            name: "System integrity check",
            desc: "Checked at boot",
            label: if ig { "On" } else { "Off" }.into(),
            kind: if ig { CK_ON } else { CK_ATTN },
        },
        Lay {
            name: "Quarantine",
            desc: "Isolates detected files you confirm",
            label: if qn == 0 {
                "Ready".into()
            } else {
                format!("{} held", qn)
            },
            kind: if qn == 0 { CK_ON } else { CK_ATTN },
        },
        Lay {
            name: "Real-time protection",
            desc: "Not built yet (scan on demand only)",
            label: "Inactive".into(),
            kind: CK_INACTIVE,
        },
    ]
}
/// (state 0 ok / 1 attention / 2 scanning, head, line1, line2, colour)
fn overall() -> (i32, &'static str, &'static str, &'static str, u32) {
    let age = engine::signature_age_days();
    let last = engine::hist(0);
    if engine::busy() {
        return (
            2,
            "Scanning",
            "Scan in progress",
            "Open Scan to follow it",
            h_amberhi(),
        );
    }
    if engine::engine().is_none() {
        return (
            1,
            "Not ready",
            "Scanner not found",
            "Install ClamAV (clamscan)",
            H_RED,
        );
    }
    if let Some(l) = &last {
        if l.result == engine::DETECTED {
            return (
                1,
                "Attention",
                "Threats in the last scan",
                "Nothing changed unless you quarantine. See Threats.",
                H_RED,
            );
        }
    }
    if age < 0 || age > 14 {
        return (
            1,
            "Attention",
            "Signatures need attention",
            if age < 0 {
                "No signature database found"
            } else {
                "Signature database is over 14 days old"
            },
            h_amberhi(),
        );
    }
    (
        0,
        "Protected",
        if last.is_some() {
            "No threats in the last scan"
        } else {
            "No scan has run yet"
        },
        "Protection is up to date",
        H_GREEN,
    )
}

// ---- splash steps: add ONE line to add a start-up feature (label, minimum ms, work) ----
const STEPS: [(&str, i64, fn()); 4] = [
    ("Locating the scanner engine", 700, || {
        let _ = engine::engine();
    }),
    ("Reading signature database", 800, || {
        let _ = engine::signature_age_days();
    }),
    ("Loading scan history", 600, || {
        let _ = engine::hist_count();
        let _ = quar::count();
    }),
    ("Checking protection layers", 700, || {
        let _ = (fw_ok(), integ_ok(), sys::euid());
    }),
];

struct Hit {
    id: i32,
    x: i32,
    y: i32,
    w: i32,
    h: i32,
}
struct Confirm {
    kind: u8,
    id: i64,
    path: String,
    threat: String,
} // 1 quarantine, 2 restore, 3 delete
struct Ui {
    slot: i32,
    cw: i32,
    ch: i32,
    page: usize,
    mx: i32,
    my: i32,
    last_sig: i64,
    hscroll: i32,
    focus: i32,
    phase: u32,
    hits: Vec<Hit>,
    path: String,
    splash: bool,
    splash_t0: i64,
    splash_freeze: i64,
    splash_ran: usize,
    hero: Option<Vec<u32>>,
    hero_tried: bool,
    set_loaded: bool,
    sched: i32,
    splash_on: bool,
    last_auto: i64,
    sched_t0: i64,
    sched_last: i64,
    pick_dir: String,
    pick_ent: Vec<String>,
    pick_scroll: i32,
    pick_excl: bool,
    confirm: Option<Confirm>,
    toast: Option<(String, i64, bool)>,
    thr_vis: Vec<(String, String)>,
}
thread_local! { static UI: RefCell<Ui> = RefCell::new(Ui::new()); }
pub fn open() {
    UI.with(|u| u.borrow_mut().open())
}
pub fn pump() {
    UI.with(|u| u.borrow_mut().pump())
}

impl Ui {
    fn new() -> Ui {
        Ui {
            slot: -1,
            cw: 0,
            ch: 0,
            page: 0,
            mx: -1,
            my: -1,
            last_sig: -1,
            hscroll: 0,
            focus: HT_NONE,
            phase: 0,
            hits: vec![],
            path: String::new(),
            splash: false,
            splash_t0: 0,
            splash_freeze: -1,
            splash_ran: 0,
            hero: None,
            hero_tried: false,
            set_loaded: false,
            sched: 0,
            splash_on: true,
            last_auto: 0,
            sched_t0: 0,
            sched_last: 0,
            pick_dir: String::new(),
            pick_ent: vec![],
            pick_scroll: 0,
            pick_excl: false,
            confirm: None,
            toast: None,
            thr_vis: vec![],
        }
    }
    // ---------- settings / scheduler ----------
    fn set_file() -> String {
        match std::env::var("SAAROS_HEXO_SETTINGS") {
            Ok(e) if !e.is_empty() => e,
            _ => format!("{}/.hexoshield-settings", sys::home_dir()),
        }
    }
    fn settings_load(&mut self) {
        if self.set_loaded {
            return;
        }
        self.set_loaded = true;
        let Ok(t) = fs::read_to_string(Self::set_file()) else {
            return;
        };
        for l in t.lines() {
            if let Some(v) = l
                .strip_prefix("sched=")
                .and_then(|v| v.trim().parse::<i32>().ok())
            {
                if (0..=2).contains(&v) {
                    self.sched = v;
                }
            } else if let Some(v) = l
                .strip_prefix("splash=")
                .and_then(|v| v.trim().parse::<i32>().ok())
            {
                self.splash_on = v != 0;
            } else if let Some(v) = l
                .strip_prefix("last_auto=")
                .and_then(|v| v.trim().parse::<i64>().ok())
            {
                self.last_auto = v;
            }
        }
    }
    fn settings_save(&self) {
        let _ = fs::write(
            Self::set_file(),
            format!(
                "sched={}\nsplash={}\nlast_auto={}\n",
                self.sched, self.splash_on as i32, self.last_auto
            ),
        );
    }
    fn sched_tick(&mut self) {
        // every frame, even with the window closed
        self.settings_load();
        if self.sched == 0 {
            return;
        }
        let n = sys::now_ms();
        let test = std::env::var("SAAROS_HEXO_SCHED_TEST").is_ok();
        if self.sched_t0 == 0 {
            self.sched_t0 = n.max(1);
            return;
        }
        if n - self.sched_t0 < 60000 && !test {
            return;
        } // never during boot
        if n - self.sched_last < 30000 && !test {
            return;
        }
        self.sched_last = n;
        if engine::busy() || engine::engine().is_none() {
            return;
        }
        let now = sys::now_secs();
        if now - self.last_auto < if self.sched == 1 { 86400 } else { 604800 } {
            return;
        }
        if engine::scan_start(&sys::home_dir()) == 0 {
            self.last_auto = now;
            self.settings_save();
        }
    }
    // ---------- folder picker ----------
    fn pick_read(&mut self) {
        self.pick_ent.clear();
        self.pick_scroll = 0;
        let Ok(rd) = fs::read_dir(&self.pick_dir) else {
            return;
        };
        for e in rd.flatten() {
            let n = e.file_name().to_string_lossy().into_owned();
            if n.starts_with('.') || n.len() >= 64 {
                continue;
            }
            if fs::symlink_metadata(e.path())
                .map(|m| m.is_dir())
                .unwrap_or(false)
            {
                self.pick_ent.push(n);
            }
            if self.pick_ent.len() >= 200 {
                break;
            }
        }
        self.pick_ent.sort_by_key(|s| s.to_lowercase());
    }
    fn pick_go(&mut self, p: &str) {
        if p.len() >= engine::PATH_MAX {
            return;
        }
        self.pick_dir = p.to_string();
        self.pick_read();
    }
    fn pick_up(&mut self) {
        if let Some(p) = self.pick_dir.rfind('/') {
            self.pick_dir.truncate(if p == 0 { 1 } else { p });
            self.pick_read();
        }
    }
    fn pick_enter(&mut self, i: i32) {
        if i < 0 || i as usize >= self.pick_ent.len() {
            return;
        }
        let p = format!(
            "{}/{}",
            if self.pick_dir == "/" {
                ""
            } else {
                &self.pick_dir
            },
            self.pick_ent[i as usize]
        );
        self.pick_go(&p);
    }
    // ---------- widgets ----------
    fn hot(&self, x: i32, y: i32, w: i32, h: i32) -> bool {
        self.mx >= x && self.my >= y && self.mx < x + w && self.my < y + h
    }
    fn add_hit(&mut self, id: i32, x: i32, y: i32, w: i32, h: i32) {
        if self.hits.len() < 160 {
            self.hits.push(Hit { id, x, y, w, h });
        }
    }
    fn focus_ring(&self, id: i32, x: i32, y: i32, w: i32, h: i32, r: i32) {
        if self.focus == id {
            gfx::ring(x - 2, y - 2, w + 4, h + 4, r + 2, 2, h_amberhi());
        }
    }
    /// kind 0 primary (amber), 1 secondary (outline), 2 dark-on-amber, 3 danger
    fn button(
        &mut self,
        id: i32,
        x: i32,
        y: i32,
        w: i32,
        h: i32,
        t: &str,
        kind: i32,
        enabled: bool,
    ) {
        let hv = enabled && self.hot(x, y, w, h);
        let face = if kind == 1 { FACE_BODY } else { FACE_BOLD };
        let (bg, fg) = if !enabled {
            (h_surf2(), h_dim())
        } else {
            match kind {
                0 => (if hv { h_amberhi() } else { h_amber() }, h_ink()),
                2 => (if hv { rgb(0x2A, 0x24, 0x1B) } else { h_ink() }, h_text()),
                3 => (if hv { rgb(0xF5, 0x93, 0x93) } else { H_RED }, h_ink()),
                _ => (if hv { h_surf2() } else { h_surf() }, h_text()),
            }
        };
        gfx::rrect(x, y, w, h, 9, bg, 255);
        if enabled && kind == 1 {
            gfx::ring(x, y, w, h, 9, 1, mix(h_amber(), h_border(), 35));
        }
        gfx::text(
            x + (w - gfx::text_w(t, face)) / 2,
            y + (h - 18) / 2,
            t,
            fg,
            face,
        );
        if enabled {
            self.add_hit(id, x, y, w, h);
            self.focus_ring(id, x, y, w, h, 9);
        }
    }
    fn segmented(&mut self, idbase: i32, x: i32, y: i32, lab: &[&str], sel: usize) {
        let w = 76;
        gfx::rrect(x, y, w * lab.len() as i32 + 4, 32, 10, h_surf2(), 255);
        for (i, l) in lab.iter().enumerate() {
            let bx = x + 2 + i as i32 * w;
            let on = i == sel;
            let hv = self.hot(bx, y + 2, w, 28);
            if on {
                gfx::rrect(bx, y + 2, w, 28, 8, h_amber(), 255);
            } else if hv {
                gfx::rrect(bx, y + 2, w, 28, 8, h_surf3(), 255);
            }
            gfx::text(
                bx + (w - gfx::text_w(l, FACE_BODY)) / 2,
                y + 7,
                l,
                if on { h_ink() } else { h_muted() },
                if on { FACE_BOLD } else { FACE_BODY },
            );
            self.add_hit(idbase + i as i32, bx, y + 2, w, 28);
            self.focus_ring(idbase + i as i32, bx, y + 2, w, 28, 8);
        }
    }
    fn header(&self, title: &str, sub: Option<&str>) {
        gfx::text(RAIL_W + PAD, 18, title, h_text(), FACE_LARGE);
        if let Some(s) = sub {
            gfx::text(
                RAIL_W + PAD,
                50,
                &ellipsize(s, self.cw - RAIL_W - 2 * PAD - 160, FACE_BODY),
                h_muted(),
                FACE_BODY,
            );
        }
    }
    fn status_ring(&self, cx: i32, cy: i32, d: i32, c: u32, mode: i32) {
        for k in 0..160 {
            let a = k as f64 * std::f64::consts::TAU / 160.0;
            gfx::rrect(
                cx + (a.cos() * (d / 2 - 3) as f64) as i32 - 3,
                cy + (a.sin() * (d / 2 - 3) as f64) as i32 - 3,
                6,
                6,
                3,
                c,
                255,
            );
        }
        let u = d / 10;
        match mode {
            0 => {
                for k in 0..3 {
                    gfx::line(cx - 3 * u, cy + k, cx - u, cy + 2 * u + k, c);
                    gfx::line(cx - u, cy + 2 * u + k, cx + 3 * u, cy - 2 * u + k, c);
                }
            }
            1 => {
                gfx::rrect(cx - 2, cy - 3 * u, 5, 4 * u, 2, c, 255);
                gfx::rrect(cx - 2, cy + u + 2, 5, 5, 2, c, 255);
            }
            _ => {
                let a = (self.phase % 90) as f64 * std::f64::consts::TAU / 90.0;
                gfx::rrect(
                    cx + (a.cos() * (d / 2 - 2) as f64) as i32 - 6,
                    cy + (a.sin() * (d / 2 - 2) as f64) as i32 - 6,
                    12,
                    12,
                    6,
                    h_amberhi(),
                    255,
                );
            }
        }
    }
    fn toast_set(&mut self, msg: &str, ok: bool) {
        self.toast = Some((msg.to_string(), sys::now_ms() + 5000, ok));
    }
    fn start_scan(&mut self, p: &str) {
        match engine::scan_start(p) {
            0 => self.page = P_SCAN,
            -2 => sys::notify("Scanner not found", "ClamAV (clamscan) is not installed."),
            -3 => sys::notify(
                "Cannot scan that location",
                "Choose an existing absolute path.",
            ),
            _ => {}
        }
    }

    // ---------- splash + watermark ----------
    fn splash_total() -> i64 {
        let sum: i64 = STEPS.iter().map(|s| s.1).sum();
        let min = std::env::var("SAAROS_HEXO_SPLASH_MS")
            .ok()
            .and_then(|v| v.parse::<i64>().ok())
            .filter(|v| *v > 0)
            .unwrap_or(SPLASH_MIN_MS);
        sum.max(min)
    }
    fn load_hero(&mut self) {
        if self.hero_tried {
            return;
        }
        self.hero_tried = true;
        self.hero = gfx::decode_jpeg(HERO, HERO_W, HERO_H);
    }
    fn watermark(&mut self, cv: &mut [u32]) {
        // the PDF hero hexagon, drawn ADDITIVELY and faint: only its light parts lift pixels, so no text is ever hidden
        if self.cw < 760 || self.ch < 420 {
            return;
        }
        self.load_hero();
        let Some(hero) = self.hero.as_ref() else {
            return;
        };
        let pct = if engine::busy() {
            34 + (14.0 * (self.phase as f64 * 0.08).sin()) as i32
        } else {
            WM_PCT
        };
        let (hx, hy) = (self.cw - HERO_W - 20, self.ch - HERO_H - 10);
        for yy in 0..HERO_H {
            let dy = hy + yy;
            if dy < 0 || dy >= self.ch {
                continue;
            }
            for xx in 0..HERO_W {
                let dx = hx + xx;
                if dx < 0 || dx >= self.cw {
                    continue;
                }
                let h = hero[(yy * HERO_W + xx) as usize];
                let r = ((h >> 16) & 255) as i32 - 0x0E - 3;
                let g = ((h >> 8) & 255) as i32 - 0x0F - 3;
                let b = (h & 255) as i32 - 0x11 - 3;
                if r < 0 && g < 0 && b < 0 {
                    continue;
                }
                let (r, g, b) = (r.max(0), g.max(0), b.max(0));
                let i = (dy * self.cw + dx) as usize;
                let c = cv[i];
                let (rr, gg, bb) = (
                    (((c >> 16) & 255) as i32 + r * pct / 100).min(255),
                    (((c >> 8) & 255) as i32 + g * pct / 100).min(255),
                    ((c & 255) as i32 + b * pct / 100).min(255),
                );
                cv[i] = ((rr as u32) << 16) | ((gg as u32) << 8) | bb as u32;
            }
        }
    }
    fn draw_splash(&mut self) {
        let (cvp, cw, ch) = gfx::canvas(self.slot);
        if cvp.is_null() {
            return;
        }
        self.cw = cw;
        self.ch = ch;
        let el = if self.splash_freeze >= 0 {
            self.splash_freeze
        } else {
            sys::now_ms() - self.splash_t0
        };
        let total = Self::splash_total();
        if self.splash_freeze < 0 && el >= total {
            self.splash = false;
            self.last_sig = -1;
            self.draw();
            return;
        }
        let n = STEPS.len();
        let idx = ((el * n as i64 / total) as usize).min(n - 1);
        while self.splash_ran <= idx {
            (STEPS[self.splash_ran].2)();
            self.splash_ran += 1;
        }
        let cv = unsafe { std::slice::from_raw_parts_mut(cvp, (cw * ch) as usize) };
        gfx::target(cvp, cw, ch);
        cv.fill(h_bg());
        self.load_hero();
        let a = if el >= 700 {
            100
        } else {
            (el * 100 / 700) as i32
        }; // 0.7 s fade-in
        if let (Some(hero), true) = (self.hero.as_ref(), cw >= 720) {
            let (hx, hy) = (cw - HERO_W - 56, (ch - HERO_H) / 2);
            for yy in 0..HERO_H {
                let dy = hy + yy;
                if dy < 0 || dy >= ch {
                    continue;
                }
                for xx in 0..HERO_W {
                    let dx = hx + xx;
                    if dx < 0 || dx >= cw {
                        continue;
                    }
                    let p = hero[(yy * HERO_W + xx) as usize];
                    cv[(dy * cw + dx) as usize] = if a >= 100 { p } else { mix(h_bg(), p, a) };
                }
            }
        }
        let x = 64;
        let mut y = (ch / 2 - 150).max(24);
        shield(x, y, h_amber());
        gfx::text(x + 52, y + 2, "HexoShield", h_text(), FACE_LARGE);
        gfx::text(
            x + 52,
            y + 32,
            "Built-in antivirus for SaarOS",
            h_muted(),
            FACE_BODY,
        );
        y += 84;
        for (i, s) in STEPS.iter().enumerate() {
            let done = i < idx || (self.splash_freeze < 0 && el >= total);
            let cur = i == idx && !done;
            if done {
                for (a, b, c, d) in [
                    (2, 9, 7, 14),
                    (7, 14, 16, 4),
                    (2, 10, 7, 15),
                    (7, 15, 16, 5),
                ] {
                    gfx::line(x + a, y + b, x + c, y + d, H_GREEN);
                }
            } else {
                let c = if cur { h_amberhi() } else { h_dim() };
                gfx::rrect(
                    x + 3,
                    y + 3,
                    12,
                    12,
                    6,
                    if cur && (self.phase / 15) % 2 == 1 {
                        mix(h_bg(), h_amber(), 55)
                    } else {
                        c
                    },
                    255,
                );
            }
            gfx::text(
                x + 30,
                y,
                s.0,
                if done {
                    h_muted()
                } else if cur {
                    h_text()
                } else {
                    h_dim()
                },
                FACE_BODY,
            );
            y += 30;
        }
        y += 14;
        let bw = 340;
        gfx::rrect(x, y, bw, 6, 3, h_surf3(), 255);
        let e = el.min(total);
        let fillw = (bw as i64 * e / total) as i32;
        if fillw > 6 {
            gfx::rrect(x, y, fillw, 6, 3, h_amber(), 255);
        }
        gfx::text(
            x + bw + 14,
            y - 6,
            &format!("{}%", 100 * e / total),
            h_muted(),
            FACE_BODY,
        );
        gfx::text(
            x,
            ch - 40,
            "Click or press any key to skip",
            h_dim(),
            FACE_BODY,
        );
        gfx::target(std::ptr::null_mut(), 0, 0);
        gfx::dirty();
    }

    // ---------- pages ----------
    fn draw_overview(&mut self) {
        let (st, head, l1, l2, col) = overall();
        let eng = engine::engine().is_some();
        let busy = engine::busy();
        self.header(
            "Overview",
            Some(match st {
                0 => "Your system is protected",
                2 => "A scan is running",
                _ => "Your system needs attention",
            }),
        );
        self.button(
            HT_QUICK,
            self.cw - PAD - 130,
            22,
            130,
            34,
            if busy { "Scanning..." } else { "Quick scan" },
            1,
            !busy && eng,
        );
        let x = RAIL_W + PAD;
        let w = self.cw - x - PAD;
        let mut y = HEAD_H;
        let gap = 16;
        let fw = (w * 30 / 100).max(210);
        let sw = w - fw - gap;
        let th = 134;
        card(x, y, sw, th);
        gfx::text(x + 22, y + 18, head, col, FACE_LARGE);
        gfx::text(x + 22, y + 52, l1, h_text(), FACE_BOLD);
        gfx::text(
            x + 22,
            y + 92,
            &ellipsize(l2, sw - 22 - 130, FACE_BODY),
            h_muted(),
            FACE_BODY,
        );
        self.status_ring(
            x + sw - 70,
            y + th / 2,
            84,
            col,
            if st == 0 {
                0
            } else if st == 2 {
                2
            } else {
                1
            },
        );
        let fx = x + sw + gap;
        gfx::rrect(fx, y, fw, th, 14, h_amber(), 255);
        gfx::text(fx + 20, y + 14, "Scan folder", h_ink(), FACE_LARGE);
        gfx::text(
            fx + 20,
            y + 46,
            "Manually scan a folder",
            h_ink(),
            FACE_BODY,
        );
        gfx::text(fx + 20, y + 66, "for threats", h_ink(), FACE_BODY);
        self.button(
            HT_CHOOSE,
            fx + 20,
            y + th - 48,
            fw - 40,
            34,
            "Choose folder",
            2,
            !busy && eng,
        );
        y += th + 22;
        let lw = w * 55 / 100;
        let rw = w - lw - gap;
        let mut bh = (self.ch - y - PAD).max(200);
        gfx::text(x, y, "Recent activity", h_text(), FACE_BOLD);
        gfx::text(x + lw + gap, y, "Protection layers", h_text(), FACE_BOLD);
        y += 30;
        bh -= 30;
        let n = engine::hist_count();
        if n == 0 && engine::signature_age_days() < 0 {
            empty_state(
                x,
                y,
                lw,
                bh,
                "No results to show",
                "Run a scan to see results here.",
            );
        } else {
            card(x, y, lw, bh);
            let mut ry = y + 12;
            let rows = (bh - 12) / 54;
            let mut k = 0;
            let mut i = 0;
            while i < n && k < rows - 1 {
                if let Some(e) = engine::hist(i) {
                    let a = ago(e.when);
                    gfx::rrect(x + 10, ry, lw - 20, 46, 9, h_surf2(), 255);
                    gfx::text(
                        x + 22,
                        ry + 4,
                        match e.result {
                            engine::STOPPED => "Scan stopped",
                            engine::ERROR => "Scan failed",
                            _ => "Folder scan completed",
                        },
                        h_text(),
                        FACE_BODY,
                    );
                    let s = if e.result == engine::DETECTED {
                        format!("{} threat{} found", e.threats, plural(e.threats))
                    } else if e.result == engine::CLEAN {
                        "No threats found".into()
                    } else {
                        result_word(e.result).to_string()
                    };
                    gfx::text(x + 22, ry + 24, &s, h_dim(), FACE_BODY);
                    gfx::text(
                        x + lw - 22 - gfx::text_w(&a, FACE_BODY),
                        ry + 14,
                        &a,
                        result_col(e.result),
                        FACE_BODY,
                    );
                }
                i += 1;
                k += 1;
                ry += 54;
            }
            if k < rows {
                let age = engine::signature_age_days();
                gfx::rrect(x + 10, ry, lw - 20, 46, 9, h_surf2(), 255);
                gfx::text(x + 22, ry + 4, "Signatures", h_text(), FACE_BODY);
                let s = if age < 0 {
                    "Missing".to_string()
                } else if age == 0 {
                    "Updated today".into()
                } else {
                    format!("{} day{} old", age, plural(age))
                };
                gfx::text(x + 22, ry + 24, "ClamAV database", h_dim(), FACE_BODY);
                gfx::text(
                    x + lw - 22 - gfx::text_w(&s, FACE_BODY),
                    ry + 14,
                    &s,
                    if age < 0 || age > 14 {
                        H_WARNHI
                    } else {
                        H_GREEN
                    },
                    FACE_BODY,
                );
            }
        }
        let px = x + lw + gap;
        card(px, y, rw, bh);
        let ls = layers();
        let rh = ((bh - 20) / ls.len() as i32).min(46);
        let mut ry = y + 10;
        for l in &ls {
            gfx::rrect(px + 10, ry + 2, rw - 20, rh - 4, 9, h_surf2(), 255);
            gfx::text(
                px + 22,
                ry + (rh - 18) / 2,
                &ellipsize(l.name, rw - 40 - 96, FACE_BODY),
                h_text(),
                FACE_BODY,
            );
            chip(px + rw - 20, ry + (rh - 24) / 2, &l.label, l.kind);
            ry += rh;
        }
    }
    fn draw_scan(&mut self) {
        let busy = engine::busy();
        self.header(
            "Scan",
            Some(if busy {
                "Scanning. Stop it any time; nothing is changed."
            } else {
                "Choose a location, then start a recursive scan."
            }),
        );
        let x = RAIL_W + PAD;
        let w = self.cw - x - PAD;
        let mut y = HEAD_H;
        let mut cx = x;
        for i in 0..4 {
            let cwid = gfx::text_w(CHIP_NAME[i], FACE_BODY) + 28;
            let sel = chip_path(i) == self.path;
            let hv = self.hot(cx, y, cwid, 30) && !busy;
            gfx::rrect(
                cx,
                y,
                cwid,
                30,
                15,
                if sel {
                    mix(h_surf(), h_amber(), 26)
                } else if hv {
                    h_surf3()
                } else {
                    h_surf2()
                },
                255,
            );
            gfx::ring(
                cx,
                y,
                cwid,
                30,
                15,
                1,
                if sel { h_amber() } else { h_border() },
            );
            gfx::text(
                cx + 14,
                y + 6,
                CHIP_NAME[i],
                if sel { h_text() } else { h_muted() },
                FACE_BODY,
            );
            if !busy {
                self.add_hit(HT_CHIP + i as i32, cx, y, cwid, 30);
                self.focus_ring(HT_CHIP + i as i32, cx, y, cwid, 30, 15);
            }
            cx += cwid + 8;
        }
        y += 44;
        let (bw, brw) = (120, 100);
        let fw = (w - bw - 8 - bw - 8 - brw - 8).max(160);
        gfx::rrect(x, y, fw, 40, 9, h_surf2(), 255);
        gfx::ring(
            x,
            y,
            fw,
            40,
            9,
            1,
            if busy { h_border() } else { h_amber() },
        );
        let shown = ellipsize(
            if self.path.is_empty() {
                "Type an absolute path, for example /home/saaros"
            } else {
                &self.path
            },
            fw - 28,
            FACE_BODY,
        );
        gfx::text(
            x + 14,
            y + 11,
            &shown,
            if self.path.is_empty() {
                h_dim()
            } else {
                h_text()
            },
            FACE_BODY,
        );
        if !busy && (self.phase / 30) % 2 == 0 {
            gfx::rect(
                x + 16
                    + if self.path.is_empty() {
                        0
                    } else {
                        gfx::text_w(&shown, FACE_BODY)
                    },
                y + 10,
                2,
                20,
                h_amber(),
            );
        }
        self.add_hit(HT_FIELD, x, y, fw, 40);
        self.button(HT_BROWSE, x + fw + 8, y, brw, 40, "Browse", 1, !busy);
        let p = self.path.clone();
        let _ = p;
        self.button(
            HT_START,
            x + fw + 8 + brw + 8,
            y,
            bw,
            40,
            if busy { "Scanning..." } else { "Start scan" },
            0,
            !busy && engine::engine().is_some(),
        );
        self.button(
            HT_STOP,
            x + fw + 8 + brw + 8 + bw + 8,
            y,
            bw,
            40,
            "Stop",
            1,
            busy,
        );
        y += 54;
        if busy {
            gfx::rrect(x, y, w, 6, 3, h_surf3(), 255);
            let seg = w / 5;
            let run = w - seg;
            let mut off = ((self.phase as i64 * 4) % (2 * run as i64)) as i32;
            if off > run {
                off = 2 * run - off;
            }
            gfx::rrect(x + off, y, seg, 6, 3, h_amber(), 255);
            let t = engine::threats();
            gfx::text(
                x,
                y + 14,
                &format!(
                    "Scanning for {} s   -   {} detection{} so far",
                    engine::elapsed(),
                    t,
                    plural(t)
                ),
                h_muted(),
                FACE_BODY,
            );
        } else if engine::engine().is_none() {
            gfx::text(
                x,
                y,
                "ClamAV (clamscan) was not found. Install it, then reopen HexoShield.",
                H_RED,
                FACE_BODY,
            );
        }
        y += 40;
        let lh = (self.ch - y - PAD).max(80);
        card(x, y, w, lh);
        gfx::text(x + 16, y + 10, "Activity log", h_text(), FACE_BOLD);
        let rows = ((lh - 44) / 20).max(0) as usize;
        let log = engine::log_lines();
        let from = log.len().saturating_sub(rows);
        let mut ly = y + 38;
        if log.is_empty() {
            gfx::text(x + 16, ly, "No scan output yet.", h_dim(), FACE_BODY);
        }
        for l in &log[from..] {
            gfx::text(
                x + 16,
                ly,
                &ellipsize(l, w - 32, FACE_BODY),
                if l.ends_with(" FOUND") {
                    H_RED
                } else {
                    h_muted()
                },
                FACE_BODY,
            );
            ly += 20;
        }
    }
    fn draw_prot(&mut self) {
        let (_, head, _, l2, col) = overall();
        self.header("Protection", Some("Protection layers at a glance"));
        let x = RAIL_W + PAD;
        let w = self.cw - x - PAD;
        let mut y = HEAD_H;
        let gap = 14;
        let mw = (w - 2 * gap) / 3;
        card(x, y, mw, 96);
        gfx::text(x + 16, y + 12, head, h_muted(), FACE_BODY);
        let last = engine::hist(0);
        let tt = if engine::busy() {
            "Scanning"
        } else if last.as_ref().map_or(false, |l| l.threats > 0) {
            "Threats"
        } else {
            "No threats"
        };
        gfx::text(
            x + 16,
            y + 34,
            &ellipsize(tt, mw - 32, FACE_LARGE),
            col,
            FACE_LARGE,
        );
        gfx::text(
            x + 16,
            y + 68,
            &ellipsize(l2, mw - 32, FACE_BODY),
            h_dim(),
            FACE_BODY,
        );
        metric(
            x + mw + gap,
            y,
            mw,
            "Recent scans",
            &engine::hist_count().to_string(),
            &match &last {
                Some(l) => format!("Last scan {}", ago(l.when)),
                None => "No scan yet".into(),
            },
            h_text(),
        );
        let age = engine::signature_age_days();
        metric(
            x + 2 * (mw + gap),
            y,
            mw,
            "Signatures",
            &if age < 0 {
                "Missing".to_string()
            } else if age == 0 {
                "Today".into()
            } else {
                format!("{} d old", age)
            },
            "ClamAV database",
            if age < 0 {
                H_RED
            } else if age > 14 {
                H_WARNHI
            } else {
                H_GREEN
            },
        );
        y += 96 + 14;
        {
            let up = update::busy();
            card(x, y, w, 56);
            gfx::text(x + 20, y + 8, "Signature updates", h_text(), FACE_BOLD);
            let col2 = if !up && update::result() == update::FAIL {
                H_RED
            } else {
                h_dim()
            };
            gfx::text(
                x + 20,
                y + 30,
                &ellipsize(&update::status(), w - 40 - 170, FACE_BODY),
                col2,
                FACE_BODY,
            );
            self.button(
                HT_UPD,
                x + w - 170,
                y + 8,
                150,
                40,
                if up { "Updating..." } else { "Update now" },
                if age < 0 || age > 14 { 0 } else { 1 },
                !up && update::available(),
            );
        }
        y += 56 + 14;
        let ls = layers();
        let rh = 46;
        let need = ls.len() as i32 * rh + 16;
        let lh = (self.ch - y - PAD - 110).max(need);
        card(x, y, w, lh);
        let mut ry = y + 8;
        for (i, l) in ls.iter().enumerate() {
            gfx::text(x + 20, ry + 2, l.name, h_text(), FACE_BOLD);
            gfx::text(
                x + 20,
                ry + 22,
                &ellipsize(l.desc, w - 40 - 130, FACE_BODY),
                h_dim(),
                FACE_BODY,
            );
            chip(x + w - 20, ry + 11, &l.label, l.kind);
            if i + 1 < ls.len() {
                gfx::rect(x + 20, ry + rh - 1, w - 40, 1, h_border());
            }
            ry += rh;
        }
        if y + lh + 14 + 96 <= self.ch {
            note_card(x, y + lh + 14, w);
        }
    }
    fn draw_threats(&mut self) {
        self.header(
            "Threats",
            Some("Detections from the last scan. Nothing is removed unless you confirm."),
        );
        let x = RAIL_W + PAD;
        let w = self.cw - x - PAD;
        let y = HEAD_H;
        self.thr_vis.clear();
        let found: Vec<(String, String)> = engine::log_lines()
            .iter()
            .filter_map(|l| parse_found(l))
            .collect();
        if found.is_empty() {
            empty_state(
                x,
                y,
                w,
                200,
                "No results to show",
                "Run a scan to see results here.",
            );
            return;
        }
        let rows = (((self.ch - y - PAD) / 56).max(1)) as usize;
        let maxs = found.len().saturating_sub(rows) as i32;
        self.hscroll = self.hscroll.clamp(0, maxs);
        let busy = engine::busy();
        let can = quar::count() < quar::Q_MAX;
        for (k, (p, th)) in found
            .iter()
            .skip(self.hscroll as usize)
            .take(rows)
            .enumerate()
        {
            let ry = y + k as i32 * 56;
            gfx::rrect(x, ry, w, 48, 10, H_REDBG, 255);
            gfx::ring(x, ry, w, 48, 10, 1, mix(H_REDBG, H_RED, 40));
            gfx::rrect(x + 14, ry + 18, 12, 12, 6, H_RED, 255);
            gfx::text(
                x + 38,
                ry + 6,
                &ellipsize(p, w - 38 - 160, FACE_BODY),
                h_text(),
                FACE_BODY,
            );
            gfx::text(
                x + 38,
                ry + 26,
                &ellipsize(th, w - 38 - 160, FACE_BODY),
                h_muted(),
                FACE_BODY,
            );
            let exists = fs::symlink_metadata(p).is_ok();
            if exists {
                self.button(
                    HT_QADD + k as i32,
                    x + w - 16 - 120,
                    ry + 8,
                    120,
                    32,
                    "Quarantine",
                    1,
                    !busy && can,
                );
            } else {
                chip(x + w - 16, ry + 12, "Moved or removed", CK_INACTIVE);
            }
            self.thr_vis.push((p.clone(), th.clone()));
        }
    }
    fn draw_quar(&mut self) {
        let n = quar::count();
        self.header(
            "Quarantine",
            Some(&if n == 0 {
                "Nothing is isolated".to_string()
            } else {
                format!(
                    "{} file{} isolated. Restore or delete them here.",
                    n,
                    if n == 1 { "" } else { "s" }
                )
            }),
        );
        let x = RAIL_W + PAD;
        let w = self.cw - x - PAD;
        let y = HEAD_H;
        if n == 0 {
            empty_state(
                x,
                y,
                w,
                150,
                "Quarantine is empty",
                "Files only move here when you confirm it on the Threats page.",
            );
            note_card(x, y + 168, w);
            return;
        }
        let rows = (((self.ch - y - PAD) / 72).max(1)) as usize;
        self.hscroll = self.hscroll.clamp(0, n.saturating_sub(rows) as i32);
        for k in 0..rows {
            let Some(e) = quar::get(self.hscroll as usize + k) else {
                break;
            };
            let ry = y + k as i32 * 72;
            card(x, ry, w, 64);
            let tw = w - 32 - (96 + 8 + 84) - 16;
            gfx::text(
                x + 18,
                ry + 8,
                &ellipsize(basename(&e.path), tw / 2, FACE_BOLD),
                h_text(),
                FACE_BOLD,
            );
            let meta = format!("{}  -  {}  -  {}", ago(e.when), fmt_size(e.size), e.threat);
            gfx::text(
                x + 18,
                ry + 36,
                &ellipsize(&format!("{}   ({})", e.path, meta), tw, FACE_BODY),
                h_dim(),
                FACE_BODY,
            );
            let bx = x + w - 16 - 84;
            self.button(
                HT_QREST + k as i32,
                bx - 8 - 96,
                ry + 16,
                96,
                32,
                "Restore",
                1,
                true,
            );
            self.button(HT_QDEL + k as i32, bx, ry + 16, 84, 32, "Delete", 1, true);
        }
    }
    fn draw_logs(&mut self) {
        let n = engine::hist_count();
        self.header(
            "Logs",
            Some(&format!(
                "{} scan{} recorded",
                n,
                if n == 1 { "" } else { "s" }
            )),
        );
        let x = RAIL_W + PAD;
        let w = self.cw - x - PAD;
        let y = HEAD_H;
        let rh = 56;
        let rows = (((self.ch - y - PAD) / (rh + 8)).max(1)) as usize;
        self.hscroll = self.hscroll.clamp(0, n.saturating_sub(rows) as i32);
        if n == 0 {
            empty_state(
                x,
                y,
                w,
                160,
                "No results to show",
                "Finished scans appear here, newest first.",
            );
            return;
        }
        for k in 0..rows {
            let Some(e) = engine::hist(self.hscroll as usize + k) else {
                break;
            };
            let ry = y + k as i32 * (rh + 8);
            card(x, ry, w, rh);
            gfx::rrect(x + 16, ry + 22, 12, 12, 6, result_col(e.result), 255);
            gfx::text(x + 40, ry + 8, result_word(e.result), h_text(), FACE_BOLD);
            let t = format!(
                "{}   -   {} detection{}   -   {} s",
                ago(e.when),
                e.threats,
                plural(e.threats),
                e.secs
            );
            gfx::text(
                x + w - 16 - gfx::text_w(&t, FACE_BODY),
                ry + 10,
                &t,
                h_muted(),
                FACE_BODY,
            );
            gfx::text(
                x + 40,
                ry + 32,
                &ellipsize(&e.path, w - 60, FACE_BODY),
                h_dim(),
                FACE_BODY,
            );
        }
    }
    fn draw_set(&mut self) {
        self.settings_load();
        self.header("Settings", Some("Preferences and scanner information"));
        let x = RAIL_W + PAD;
        let w = self.cw - x - PAD;
        let mut y = HEAD_H;
        card(x, y, w, 128);
        gfx::text(x + 20, y + 14, "Scheduled scan", h_text(), FACE_BOLD);
        let t = if self.last_auto > 0 {
            format!(
                "Scans your home folder while the desktop is running. Last: {}",
                ago(self.last_auto)
            )
        } else {
            "Scans your home folder while the desktop is running. Not run yet.".into()
        };
        gfx::text(
            x + 20,
            y + 36,
            &ellipsize(&t, w - 40 - 250, FACE_BODY),
            h_dim(),
            FACE_BODY,
        );
        self.segmented(
            HT_SCHED,
            x + w - 20 - 76 * 3 - 4,
            y + 16,
            &["Off", "Daily", "Weekly"],
            self.sched as usize,
        );
        gfx::rect(x + 20, y + 64, w - 40, 1, h_border());
        gfx::text(x + 20, y + 78, "Splash screen", h_text(), FACE_BOLD);
        gfx::text(
            x + 20,
            y + 100,
            "Show the loading screen when HexoShield opens.",
            h_dim(),
            FACE_BODY,
        );
        self.segmented(
            HT_SPL,
            x + w - 20 - 76 * 2 - 4,
            y + 80,
            &["On", "Off"],
            if self.splash_on { 0 } else { 1 },
        );
        y += 142;
        card(x, y, w, 214);
        let age = engine::signature_age_days();
        let rows: [(&str, String); 6] = [
            ("Scanner", engine::engine().unwrap_or_else(|| "not found (install ClamAV)".into())),
            ("Signature age", if age < 0 { "no signature database found".into() } else { format!("{} day{}", age, plural(age)) }),
            ("Scan mode", "On demand, recursive, reports infected files only".into()),
            ("Files are changed", "Only when you confirm Quarantine on a detected file".into()),
            ("Updating signatures", "Downloads and verifies the signed database files from the HexoShield GitHub release.".into()),
            ("Runs as", if sys::euid() == 0 { "root (not recommended)".into() } else { "the unprivileged desktop user".into() }),
        ];
        let mut ly = y + 14;
        for (l, v) in rows.iter() {
            gfx::text(x + 20, ly, l, h_muted(), FACE_BODY);
            gfx::text(
                x + 200,
                ly,
                &ellipsize(v, w - 220, FACE_BODY),
                h_text(),
                FACE_BODY,
            );
            ly += 31;
        }
        let ex = engine::excl_list();
        let ey = y + 250;
        let shown = ex.len().min(XSHOW);
        let eh = 60 + shown.max(1) as i32 * 30 + if ex.len() > XSHOW { 22 } else { 0 };
        card(x, ey, w, eh);
        gfx::text(x + 20, ey + 14, "Scan exclusions", h_text(), FACE_BOLD);
        gfx::text(
            x + 20,
            ey + 36,
            "Skipped by every scan. Excluded files are NOT checked for threats.",
            h_dim(),
            FACE_BODY,
        );
        self.button(
            HT_XADD,
            x + w - 20 - 120,
            ey + 14,
            120,
            32,
            "Add folder",
            1,
            true,
        );
        if ex.is_empty() {
            gfx::text(
                x + 20,
                ey + 66,
                "Nothing is excluded.",
                h_muted(),
                FACE_BODY,
            );
        }
        for (i, p) in ex.iter().take(XSHOW).enumerate() {
            let ry = ey + 62 + i as i32 * 30;
            gfx::text(
                x + 20,
                ry + 4,
                &ellipsize(p, w - 40 - 100, FACE_BODY),
                h_text(),
                FACE_BODY,
            );
            self.button(
                HT_XDEL + i as i32,
                x + w - 20 - 80,
                ry,
                80,
                26,
                "Remove",
                1,
                true,
            );
        }
        if ex.len() > XSHOW {
            gfx::text(
                x + 20,
                ey + 62 + XSHOW as i32 * 30 + 2,
                &format!("+{} more (remove one to see them)", ex.len() - XSHOW),
                h_dim(),
                FACE_BODY,
            );
        }
        gfx::text(
            x,
            y + 226,
            "HexoShield uses ClamAV (GPLv2), a separate project. See THIRD_PARTY_LICENSES.",
            h_dim(),
            FACE_BODY,
        );
    }
    fn draw_pick(&mut self) {
        self.header(
            if self.pick_excl {
                "Exclude folder"
            } else {
                "Choose folder"
            },
            None,
        );
        gfx::text(
            RAIL_W + PAD,
            50,
            &ellipsize(&self.pick_dir, self.cw - RAIL_W - 2 * PAD - 20, FACE_BODY),
            h_muted(),
            FACE_BODY,
        );
        let x = RAIL_W + PAD;
        let w = self.cw - x - PAD;
        let mut y = HEAD_H;
        let root = self.pick_dir == "/";
        self.button(HT_PICKUP, x, y, 90, 36, "Up", 1, !root);
        self.button(HT_PICKX, x + 98, y, 100, 36, "Cancel", 1, true);
        if self.pick_excl {
            self.button(
                HT_PICKGO,
                x + w - 210,
                y,
                210,
                36,
                "Exclude this folder",
                0,
                true,
            );
        } else {
            self.button(
                HT_PICKGO,
                x + w - 190,
                y,
                190,
                36,
                "Scan this folder",
                0,
                engine::engine().is_some() && !engine::busy(),
            );
        }
        y += 50;
        let lh = self.ch - y - PAD;
        let rows = (((lh - 16) / 36).max(1)) as usize;
        card(x, y, w, lh);
        let n = self.pick_ent.len();
        self.pick_scroll = self.pick_scroll.clamp(0, n.saturating_sub(rows) as i32);
        if n == 0 {
            gfx::text(
                x + 20,
                y + 20,
                "No subfolders here. Use the button above for this folder, or go Up.",
                h_dim(),
                FACE_BODY,
            );
        }
        for k in 0..rows {
            let i = self.pick_scroll as usize + k;
            if i >= n {
                break;
            }
            let ry = y + 8 + k as i32 * 36;
            if self.hot(x + 8, ry, w - 16, 34) {
                gfx::rrect(x + 8, ry, w - 16, 34, 8, h_surf2(), 255);
            }
            gfx::rrect(x + 20, ry + 11, 18, 13, 3, h_amber(), 255);
            gfx::rrect(x + 20, ry + 8, 8, 5, 2, h_amber(), 255);
            gfx::text(
                x + 50,
                ry + 8,
                &ellipsize(&self.pick_ent[i], w - 90, FACE_BODY),
                h_text(),
                FACE_BODY,
            );
            self.add_hit(HT_ROW + k as i32, x + 8, ry, w - 16, 34);
        }
        if n > rows {
            let t = format!(
                "{}-{} of {}  (Up/Down to scroll)",
                self.pick_scroll + 1,
                (self.pick_scroll as usize + rows).min(n),
                n
            );
            gfx::text(
                x + w - 20 - gfx::text_w(&t, FACE_BODY),
                y + lh - 28,
                &t,
                h_dim(),
                FACE_BODY,
            );
        }
    }
    fn draw_confirm(&mut self, cv: &mut [u32]) {
        let Some(c) = self.confirm.as_ref() else {
            return;
        };
        let (kind, path) = (c.kind, c.path.clone());
        for p in cv.iter_mut() {
            *p = mix(*p, 0, 60);
        }
        let (title, msg, yes, ykind): (&str, [&str; 2], &str, i32) = match kind {
            1 => (
                "Quarantine this file?",
                [
                    "It is moved to the quarantine folder and made unreadable.",
                    "You can restore it or delete it later. Only your own files can be moved.",
                ],
                "Quarantine",
                0,
            ),
            2 => (
                "Restore this file?",
                [
                    "It goes back to where it was. It was flagged as a threat,",
                    "so only restore it if you are sure it is safe. Nothing is overwritten.",
                ],
                "Restore",
                0,
            ),
            _ => (
                "Delete permanently?",
                [
                    "The quarantined copy is erased from the disk.",
                    "This cannot be undone.",
                ],
                "Delete",
                3,
            ),
        };
        let (w, h) = (520, 214);
        let (x, y) = ((self.cw - w) / 2, (self.ch - h) / 2);
        self.hits.clear();
        gfx::rrect(x, y, w, h, 16, h_surf(), 255);
        gfx::ring(x, y, w, h, 16, 1, if kind == 3 { H_RED } else { h_amber() });
        gfx::text(x + 24, y + 18, title, h_text(), FACE_LARGE);
        gfx::text(
            x + 24,
            y + 56,
            &ellipsize(&path, w - 48, FACE_BOLD),
            h_amberhi(),
            FACE_BOLD,
        );
        gfx::text(x + 24, y + 84, msg[0], h_muted(), FACE_BODY);
        gfx::text(x + 24, y + 104, msg[1], h_muted(), FACE_BODY);
        self.button(
            HT_NO,
            x + w - 24 - 120 - 8 - 130,
            y + h - 56,
            120,
            38,
            "Cancel",
            1,
            true,
        );
        self.button(
            HT_YES,
            x + w - 24 - 130,
            y + h - 56,
            130,
            38,
            yes,
            ykind,
            true,
        );
    }
    fn draw(&mut self) {
        let (cvp, cw, ch) = gfx::canvas(self.slot);
        if cvp.is_null() {
            return;
        }
        self.cw = cw;
        self.ch = ch;
        let cv = unsafe { std::slice::from_raw_parts_mut(cvp, (cw * ch) as usize) };
        gfx::target(cvp, cw, ch);
        self.hits.clear();
        cv.fill(h_bg());
        gfx::rect(0, 0, RAIL_W, ch, h_rail());
        gfx::rect(RAIL_W - 1, 0, 1, ch, h_border());
        shield(16, 16, h_amber());
        gfx::text(58, 22, "HexoShield", h_text(), FACE_BOLD);
        for i in 0..NPAGE {
            let y = 72 + i as i32 * (NAVH + 6);
            let sel = self.page == i || (i == P_SCAN && self.page == P_PICK);
            let hv = self.hot(8, y, RAIL_W - 16, NAVH);
            if sel {
                gfx::rrect(8, y, RAIL_W - 16, NAVH, 8, h_surf3(), 255);
                gfx::rrect(8, y + 4, 3, NAVH - 8, 1, h_amber(), 255);
            } else if hv {
                gfx::rrect(8, y, RAIL_W - 16, NAVH, 8, h_surf2(), 255);
            }
            gfx::text(
                26,
                y + 8,
                PAGE_NAME[i],
                if sel { h_text() } else { h_muted() },
                if sel { FACE_BOLD } else { FACE_BODY },
            );
            self.add_hit(HT_NAV + i as i32, 8, y, RAIL_W - 16, NAVH);
            self.focus_ring(HT_NAV + i as i32, 8, y, RAIL_W - 16, NAVH, 8);
        }
        gfx::text(18, ch - 48, "Scans never change files.", h_dim(), FACE_BODY);
        gfx::text(18, ch - 28, "Quarantine asks first.", h_dim(), FACE_BODY);
        match self.page {
            P_OVERVIEW => self.draw_overview(),
            P_SCAN => self.draw_scan(),
            P_PROT => self.draw_prot(),
            P_THREATS => self.draw_threats(),
            P_QUAR => self.draw_quar(),
            P_LOGS => self.draw_logs(),
            P_PICK => self.draw_pick(),
            _ => self.draw_set(),
        }
        self.watermark(cv);
        if let Some((msg, until, ok)) = self.toast.clone() {
            if sys::now_ms() < until {
                let w = (gfx::text_w(&msg, FACE_BODY) + 40).min(cw - RAIL_W - 2 * PAD);
                let (x, y) = (RAIL_W + (cw - RAIL_W - w) / 2, ch - 64);
                gfx::rrect(x, y, w, 40, 12, if ok { H_GREENBG } else { H_REDBG }, 255);
                gfx::ring(x, y, w, 40, 12, 1, if ok { H_GREEN } else { H_RED });
                gfx::text(
                    x + 20,
                    y + 11,
                    &ellipsize(&msg, w - 40, FACE_BODY),
                    h_text(),
                    FACE_BODY,
                );
            } else {
                self.toast = None;
            }
        }
        if self.confirm.is_some() {
            self.draw_confirm(cv);
        }
        gfx::target(std::ptr::null_mut(), 0, 0);
        gfx::dirty();
    }

    // ---------- input ----------
    fn do_confirm(&mut self) {
        let Some(c) = self.confirm.take() else { return };
        self.focus = HT_NONE;
        match c.kind {
            1 => match quar::add(&c.path, &c.threat) {
                Ok(_) => {
                    self.toast_set(&format!("Moved to quarantine: {}", basename(&c.path)), true)
                }
                Err(e) => self.toast_set(&e, false),
            },
            2 => match quar::restore(c.id) {
                Ok(_) => self.toast_set(&format!("Restored: {}", c.path), true),
                Err(e) => self.toast_set(&e, false),
            },
            _ => match quar::delete(c.id) {
                Ok(_) => self.toast_set("Deleted permanently", true),
                Err(e) => self.toast_set(&e, false),
            },
        }
    }
    fn ask(&mut self, kind: u8, id: i64, path: String, threat: String) {
        self.confirm = Some(Confirm {
            kind,
            id,
            path,
            threat,
        });
        self.focus = HT_NO;
    } // safe default focus: Cancel
    fn activate(&mut self, id: i32) {
        if self.confirm.is_some() {
            if id == HT_YES {
                self.do_confirm();
            } else if id == HT_NO {
                self.confirm = None;
                self.focus = HT_NONE;
            }
            return;
        }
        if (HT_NAV..HT_NAV + NPAGE as i32).contains(&id) {
            self.page = (id - HT_NAV) as usize;
            self.hscroll = 0;
        } else if id == HT_QUICK {
            let p = chip_path(0);
            self.path = p.clone();
            self.start_scan(&p);
        } else if id == HT_CHOOSE || id == HT_BROWSE {
            self.pick_excl = false;
            let p = if !self.path.is_empty() && engine::path_ok(&self.path) {
                self.path.clone()
            } else {
                sys::home_dir()
            };
            self.pick_go(&p);
            self.page = P_PICK;
            self.hscroll = 0;
        } else if id == HT_PICKUP {
            self.pick_up();
        } else if id == HT_PICKX {
            self.page = if self.pick_excl { P_SET } else { P_SCAN };
            self.pick_excl = false;
        } else if id == HT_PICKGO && self.pick_excl {
            let d = self.pick_dir.clone();
            self.pick_excl = false;
            self.page = P_SET;
            match engine::excl_add(&d) {
                Ok(_) => self.toast_set(&format!("Excluded from scans: {}", basename(&d)), true),
                Err(e) => self.toast_set(&e, false),
            }
        } else if id == HT_XADD {
            let h = sys::home_dir();
            self.pick_excl = true;
            self.pick_go(&h);
            self.page = P_PICK;
            self.hscroll = 0;
        } else if (HT_XDEL..HT_XDEL + XSHOW as i32).contains(&id) {
            if engine::excl_remove((id - HT_XDEL) as usize) {
                self.toast_set("Exclusion removed", true);
            }
        } else if id == HT_PICKGO {
            if engine::engine().is_some() && !engine::busy() {
                self.path = self.pick_dir.clone();
                let p = self.path.clone();
                self.start_scan(&p);
            }
        } else if (HT_ROW..HT_ROW + 40).contains(&id) {
            self.pick_enter(self.pick_scroll + (id - HT_ROW));
        } else if (HT_SCHED..HT_SCHED + 3).contains(&id) {
            self.settings_load();
            self.sched = id - HT_SCHED;
            if self.sched != 0 {
                self.last_auto = sys::now_secs();
            }
            self.settings_save();
        } else if id == HT_SPL || id == HT_SPL + 1 {
            self.settings_load();
            self.splash_on = id == HT_SPL;
            self.settings_save();
        } else if id == HT_UPD {
            match update::start() {
                0 => self.toast_set("Updating signatures...", true),
                -2 => self.toast_set(
                    "curl or sha256sum not found. Install the update tools.",
                    false,
                ),
                -1 => {}
                _ => self.toast_set("Could not start the update.", false),
            }
        } else if id == HT_START {
            let p = self.path.clone();
            self.start_scan(&p);
        } else if id == HT_STOP {
            engine::scan_stop();
        } else if (HT_CHIP..HT_CHIP + 4).contains(&id) {
            self.path = chip_path((id - HT_CHIP) as usize);
        } else if (HT_QADD..HT_QADD + 20).contains(&id) {
            if let Some((p, t)) = self.thr_vis.get((id - HT_QADD) as usize).cloned() {
                self.ask(1, 0, p, t);
            }
        } else if (HT_QREST..HT_QREST + 20).contains(&id) {
            if let Some(e) = quar::get((self.hscroll + id - HT_QREST) as usize) {
                self.ask(2, e.id, e.path, e.threat);
            }
        } else if (HT_QDEL..HT_QDEL + 20).contains(&id) {
            if let Some(e) = quar::get((self.hscroll + id - HT_QDEL) as usize) {
                self.ask(3, e.id, e.path, e.threat);
            }
        }
    }
    fn signature(&self) -> i64 {
        let mut s: i64 = self.page as i64 * 131
            + self.path.len() as i64 * 7
            + engine::busy() as i64 * 3
            + engine::log_seq() as i64 * 17
            + engine::hist_count() as i64 * 29
            + self.hscroll as i64 * 37;
        s += engine::elapsed() as i64 * 41
            + (self.mx * 11 + self.my * 13) as i64
            + (self.focus as i64 + 2) * 53
            + quar::count() as i64 * 59
            + self.confirm.is_some() as i64 * 61
            + self.toast.is_some() as i64 * 67
            + self.pick_scroll as i64 * 71
            + update::busy() as i64 * 5
            + update::seq() as i64 * 19;
        s
    }
    fn open(&mut self) {
        if self.slot >= 0 && gfx::alive(self.slot) {
            return;
        }
        let (mw, mh) = gfx::max_size();
        let (w, h) = (1000.min(mw), 640.min(mh));
        self.slot = gfx::open("hexoshield", "HexoShield", w, h);
        if self.slot < 0 {
            return;
        }
        self.page = P_OVERVIEW;
        self.hscroll = 0;
        self.focus = HT_NONE;
        self.confirm = None;
        if self.path.is_empty() {
            self.path = chip_path(0);
        }
        if let Some(n) = std::env::var("SAAROS_HEXO_PAGE")
            .ok()
            .and_then(|v| v.parse::<usize>().ok())
        {
            if n <= NPAGE {
                self.page = n;
                if n == P_PICK {
                    let h = sys::home_dir();
                    self.pick_go(&h);
                }
            }
        } // test hook
        if let Ok(a) = std::env::var("SAAROS_HEXO_AUTOSCAN") {
            self.path = a.clone();
            self.start_scan(&a);
        } // test hook
        self.settings_load();
        self.splash = false;
        self.splash_freeze = -1;
        self.splash_ran = 0;
        if let Ok(f) = std::env::var("SAAROS_HEXO_SPLASH_FREEZE") {
            self.splash = true;
            self.splash_freeze = f.parse().unwrap_or(0);
        } else if std::env::var("SAAROS_HEXO_PAGE").is_err()
            && std::env::var("SAAROS_HEXO_AUTOSCAN").is_err()
            && std::env::var("SAAROS_HEXO_SPLASH_MS").map_or(true, |v| v != "0")
        {
            self.splash = self.splash_on;
        }
        if self.splash {
            self.splash_t0 = sys::now_ms();
        }
        self.last_sig = -1;
        if self.splash {
            self.draw_splash();
        } else {
            self.draw();
        }
    }
    fn pump(&mut self) {
        self.sched_tick();
        if self.slot < 0 {
            return;
        }
        if !gfx::alive(self.slot) {
            self.slot = -1;
            return;
        }
        self.phase = self.phase.wrapping_add(1);
        if self.splash {
            while let Some(e) = gfx::next_event(self.slot) {
                if e.kind == gfx::EV_CLOSE {
                    gfx::close(self.slot);
                    self.slot = -1;
                    self.splash = false;
                    return;
                }
                if (e.kind == gfx::EV_MOUSE_DOWN || e.kind == gfx::EV_KEY) && self.splash_freeze < 0
                {
                    self.splash = false;
                    self.last_sig = -1;
                    self.draw();
                    return;
                }
            }
            self.draw_splash();
            return;
        }
        let mut changed = false;
        while let Some(e) = gfx::next_event(self.slot) {
            match e.kind {
                gfx::EV_CLOSE => {
                    gfx::close(self.slot);
                    self.slot = -1;
                    return;
                } // a running scan keeps going; the notification reports the result
                gfx::EV_MOUSE_MOVE => {
                    self.mx = e.a;
                    self.my = e.b;
                }
                gfx::EV_MOUSE_DOWN => {
                    self.mx = e.a;
                    self.my = e.b;
                    changed = true;
                    if self.confirm.is_none() {
                        self.focus = HT_NONE;
                    }
                    let id = self
                        .hits
                        .iter()
                        .find(|h| {
                            self.mx >= h.x
                                && self.my >= h.y
                                && self.mx < h.x + h.w
                                && self.my < h.y + h.h
                        })
                        .map(|h| h.id);
                    if let Some(id) = id {
                        self.activate(id);
                    }
                }
                gfx::EV_KEY => {
                    changed = true;
                    self.key(e.a);
                }
                _ => {}
            }
        }
        let sg = self.signature();
        let anim = engine::busy()
            || update::busy()
            || self.toast.is_some()
            || (self.page == P_SCAN && self.phase % 30 == 0);
        if changed || sg != self.last_sig || anim {
            self.last_sig = sg;
            self.draw();
        }
    }
    fn key(&mut self, c: i32) {
        if self.confirm.is_some() {
            // dialog owns the keyboard
            if c == 27 {
                self.confirm = None;
                self.focus = HT_NONE;
            } else if c == 9 {
                self.focus = if self.focus == HT_NO { HT_YES } else { HT_NO };
            } else if (c == 10 || c == 13 || c == 32)
                && (self.focus == HT_YES || self.focus == HT_NO)
            {
                let f = self.focus;
                self.activate(f);
            }
            return;
        }
        if c == 9 {
            // Tab: focus ring over buttons, nav and chips
            let cur = self.hits.iter().position(|h| h.id == self.focus);
            let n = self.hits.len();
            if n == 0 {
                self.focus = HT_NONE;
                return;
            }
            let mut cand = cur.map_or(0, |i| (i + 1) % n);
            while self.hits[cand].id == HT_FIELD && n > 1 {
                cand = (cand + 1) % n;
            }
            self.focus = self.hits[cand].id;
            return;
        }
        if self.focus != HT_NONE && (c == 10 || c == 13 || c == 32) {
            let f = self.focus;
            self.focus = HT_NONE;
            self.activate(f);
            return;
        }
        if self.page == P_PICK {
            match c {
                gfx::KEY_UP => self.pick_scroll -= 1,
                gfx::KEY_DOWN => self.pick_scroll += 1,
                8 | 127 => self.pick_up(),
                27 => self.activate(HT_PICKX),
                10 | 13 => self.activate(HT_PICKGO),
                _ => {}
            }
            return;
        }
        if (c == gfx::KEY_UP || c == gfx::KEY_DOWN)
            && matches!(self.page, P_LOGS | P_THREATS | P_QUAR)
        {
            self.hscroll += if c == gfx::KEY_UP { -1 } else { 1 };
            return;
        }
        if self.page != P_SCAN || engine::busy() {
            return;
        }
        self.focus = HT_NONE;
        if c == 10 || c == 13 {
            let p = self.path.clone();
            self.start_scan(&p);
        } else if (c == 8 || c == 127) && !self.path.is_empty() {
            self.path.pop();
        } else if c == 27 {
            self.path.clear();
        } else if (32..127).contains(&c) && self.path.len() < engine::PATH_MAX - 1 {
            self.path.push(c as u8 as char);
        }
    }
}
