//! Fair-share scheduling policy for SaarOS (CFS-style, single CPU).
//! The kernel owns context switching; this crate only answers "who runs next?" and keeps the books.
//! Each slot has a virtual runtime that grows by `1000 * 1024 / weight` per timer tick, so a nice-0 task advances 1000 per tick
//! and a nice+5 task (weight 335) advances ~3057: over time CPU share is proportional to weight. `pick` returns the runnable slot
//! with the smallest virtual runtime. Fresh and waking tasks are clamped to `min_vr - WAKE_BONUS` so a sleeper cannot hoard credit
//! and a newcomer cannot starve everyone else.
#![no_std]
#[cfg(test)]
extern crate std;

use core::cell::UnsafeCell;

pub const SLOTS: usize = 32;
pub const NICE_MIN: i32 = -20;
pub const NICE_MAX: i32 = 19;
pub const WAKE_BONUS: u64 = 20_000; // 20 ticks of a nice-0 task

/// Linux CFS weights, index = nice + 20.
const WEIGHT: [u32; 40] = [
    88761, 71755, 56483, 46273, 36291, 29154, 23254, 18705, 14949, 11916, 9548, 7620, 6100, 4904, 3906, 3121, 2501, 1991, 1586,
    1277, 1024, 820, 655, 526, 423, 335, 272, 215, 172, 137, 110, 87, 70, 56, 45, 36, 29, 23, 18, 15,
];

fn weight(nice: i32) -> u64 {
    let n = nice.clamp(NICE_MIN, NICE_MAX);
    WEIGHT[(n + 20) as usize] as u64
}

#[derive(Clone, Copy)]
pub struct Sched {
    used: u32,
    nice: [i8; SLOTS],
    vr: [u64; SLOTS],
    min_vr: u64,
    last: usize,
}

impl Sched {
    pub const fn new() -> Self {
        Sched { used: 0, nice: [0; SLOTS], vr: [0; SLOTS], min_vr: 0, last: 0 }
    }
    fn ok(slot: i32) -> Option<usize> {
        if slot >= 0 && (slot as usize) < SLOTS {
            Some(slot as usize)
        } else {
            None
        }
    }
    pub fn add(&mut self, slot: i32, nice: i32) -> i32 {
        let Some(s) = Self::ok(slot) else { return -1 };
        self.used |= 1 << s;
        self.nice[s] = nice.clamp(NICE_MIN, NICE_MAX) as i8;
        self.vr[s] = self.min_vr;
        0
    }
    pub fn remove(&mut self, slot: i32) -> i32 {
        let Some(s) = Self::ok(slot) else { return -1 };
        self.used &= !(1 << s);
        0
    }
    pub fn set_nice(&mut self, slot: i32, nice: i32) -> i32 {
        let Some(s) = Self::ok(slot) else { return -1 };
        if self.used & (1 << s) == 0 {
            return -2;
        }
        self.nice[s] = nice.clamp(NICE_MIN, NICE_MAX) as i8;
        0
    }
    pub fn nice(&self, slot: i32) -> i32 {
        match Self::ok(slot) {
            Some(s) if self.used & (1 << s) != 0 => self.nice[s] as i32,
            _ => 0,
        }
    }
    /// One timer tick was spent by `slot`.
    pub fn charge(&mut self, slot: i32) -> i32 {
        let Some(s) = Self::ok(slot) else { return -1 };
        if self.used & (1 << s) == 0 {
            return -2;
        }
        self.vr[s] = self.vr[s].saturating_add(1000 * 1024 / weight(self.nice[s] as i32));
        0
    }
    /// `slot` became runnable after sleeping/blocking: cap the credit it may have saved up.
    pub fn wake(&mut self, slot: i32) -> i32 {
        let Some(s) = Self::ok(slot) else { return -1 };
        if self.used & (1 << s) == 0 {
            return -2;
        }
        let floor = self.min_vr.saturating_sub(WAKE_BONUS);
        if self.vr[s] < floor {
            self.vr[s] = floor;
        }
        0
    }
    /// Choose among the slots in `mask` (bit i = slot i is runnable). Smallest virtual runtime wins; ties go round-robin after the last pick.
    pub fn pick(&mut self, mask: u32) -> i32 {
        let cand = mask & self.used;
        if cand == 0 {
            return -1;
        }
        let mut best = SLOTS;
        for k in 1..=SLOTS {
            let s = (self.last + k) % SLOTS;
            if cand & (1 << s) != 0 && (best == SLOTS || self.vr[s] < self.vr[best]) {
                best = s;
            }
        }
        if best == SLOTS {
            return -1;
        }
        self.last = best;
        if self.vr[best] > self.min_vr {
            self.min_vr = self.vr[best];
        }
        best as i32
    }
    /// `slot` voluntarily gives up the CPU (sched_yield): move it behind every other runnable slot in `mask`.
    pub fn yield_slot(&mut self, slot: i32, mask: u32) -> i32 {
        let Some(s) = Self::ok(slot) else { return -1 };
        if self.used & (1 << s) == 0 {
            return -2;
        }
        let mut top = self.vr[s];
        for o in 0..SLOTS {
            if o != s && mask & self.used & (1 << o) != 0 && self.vr[o] > top {
                top = self.vr[o];
            }
        }
        self.vr[s] = top.saturating_add(1);
        0
    }
    pub fn vruntime(&self, slot: i32) -> u64 {
        match Self::ok(slot) {
            Some(s) => self.vr[s],
            None => 0,
        }
    }
}

struct Global(UnsafeCell<Sched>);
unsafe impl Sync for Global {} // single CPU; the kernel calls these with interrupts off
static G: Global = Global(UnsafeCell::new(Sched::new()));
fn g() -> &'static mut Sched {
    unsafe { &mut *G.0.get() }
}

#[no_mangle]
pub extern "C" fn saar_sched_reset() {
    *g() = Sched::new();
}
#[no_mangle]
pub extern "C" fn saar_sched_add(slot: i32, nice: i32) -> i32 {
    g().add(slot, nice)
}
#[no_mangle]
pub extern "C" fn saar_sched_remove(slot: i32) -> i32 {
    g().remove(slot)
}
#[no_mangle]
pub extern "C" fn saar_sched_charge(slot: i32) -> i32 {
    g().charge(slot)
}
#[no_mangle]
pub extern "C" fn saar_sched_wake(slot: i32) -> i32 {
    g().wake(slot)
}
#[no_mangle]
pub extern "C" fn saar_sched_set_nice(slot: i32, nice: i32) -> i32 {
    g().set_nice(slot, nice)
}
#[no_mangle]
pub extern "C" fn saar_sched_get_nice(slot: i32) -> i32 {
    g().nice(slot)
}
#[no_mangle]
pub extern "C" fn saar_sched_yield(slot: i32, mask: u32) -> i32 {
    g().yield_slot(slot, mask)
}
#[no_mangle]
pub extern "C" fn saar_sched_vruntime(slot: i32) -> u64 {
    g().vruntime(slot)
}
#[no_mangle]
pub extern "C" fn saar_sched_min_vruntime() -> u64 {
    g().min_vr
}
#[no_mangle]
pub extern "C" fn saar_sched_pick(mask: u32) -> i32 {
    g().pick(mask)
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Simulate `ticks` timer ticks where every slot in `slots` is always runnable; return ticks received per slot.
    fn run(s: &mut Sched, slots: &[i32], ticks: u32) -> [u32; SLOTS] {
        let mut got = [0u32; SLOTS];
        let mask = slots.iter().fold(0u32, |m, &x| m | 1 << x);
        for _ in 0..ticks {
            let p = s.pick(mask);
            assert!(p >= 0);
            s.charge(p);
            got[p as usize] += 1;
        }
        got
    }
    #[test]
    fn equal_nice_equal_share() {
        let mut s = Sched::new();
        for i in 0..3 {
            s.add(i, 0);
        }
        let g = run(&mut s, &[0, 1, 2], 3000);
        for i in 0..3 {
            assert!((g[i] as i32 - 1000).abs() <= 2, "{}", g[i]);
        }
    }
    #[test]
    fn nice_gives_proportional_share() {
        let mut s = Sched::new();
        s.add(0, 0);
        s.add(1, 5);
        let g = run(&mut s, &[0, 1], 10_000);
        let ratio = g[0] as f64 / g[1] as f64; // weights 1024 / 335 = 3.06
        assert!((ratio - 3.057).abs() < 0.1, "{}", ratio);
        let mut s = Sched::new();
        s.add(0, -10);
        s.add(1, 10);
        let g = run(&mut s, &[0, 1], 10_000);
        assert!(g[0] > g[1] * 50); // 9548 / 110 = 86
    }
    #[test]
    fn nobody_starves_even_at_nice_19() {
        let mut s = Sched::new();
        s.add(0, -20);
        s.add(1, 19);
        let g = run(&mut s, &[0, 1], 200_000);
        assert!(g[1] > 0);
    }
    #[test]
    fn ties_are_round_robin() {
        let mut s = Sched::new();
        for i in 0..4 {
            s.add(i, 0);
        }
        let mask = 0b1111;
        let a = s.pick(mask);
        s.charge(a);
        let b = s.pick(mask);
        assert_ne!(a, b);
    }
    #[test]
    fn sleeper_cannot_hoard_credit() {
        let mut s = Sched::new();
        s.add(0, 0);
        s.add(1, 0);
        run(&mut s, &[0], 100_000); // slot 1 sleeps while 0 runs
        s.wake(1);
        assert!(s.vruntime(1) >= s.vruntime(0).saturating_sub(WAKE_BONUS + 1000));
        let g = run(&mut s, &[0, 1], 1000);
        assert!(g[1] < 600); // gets its fair half (+ a small bonus), not a monopoly
        assert!(g[0] > 400);
    }
    #[test]
    fn newcomer_does_not_monopolise() {
        let mut s = Sched::new();
        s.add(0, 0);
        run(&mut s, &[0], 50_000);
        s.add(1, 0);
        let g = run(&mut s, &[0, 1], 1000);
        assert!(g[0] >= 450 && g[1] >= 450);
    }
    #[test]
    fn yield_hands_over_to_the_other_runnable_task() {
        let mut s = Sched::new();
        s.add(0, 0);
        s.add(1, 0);
        let mask = 0b11;
        let first = s.pick(mask);
        // without charging anything, the same task would win forever; a yield must switch
        for _ in 0..10 {
            let a = s.pick(mask);
            s.yield_slot(a, mask);
            let b = s.pick(mask);
            assert_ne!(a, b);
            s.yield_slot(b, mask);
        }
        let _ = first;
        assert_eq!(s.yield_slot(9, mask), -2);
        assert_eq!(s.yield_slot(-1, mask), -1);
    }
    #[test]
    fn mask_and_range_handling() {
        let mut s = Sched::new();
        assert_eq!(s.pick(0xFFFF_FFFF), -1); // nothing added
        s.add(3, 0);
        assert_eq!(s.pick(0), -1);
        assert_eq!(s.pick(1 << 5), -1); // runnable but never added
        assert_eq!(s.pick(1 << 3), 3);
        assert_eq!(s.add(-1, 0), -1);
        assert_eq!(s.add(SLOTS as i32, 0), -1);
        assert_eq!(s.charge(7), -2);
        assert_eq!(s.set_nice(7, 3), -2);
        s.remove(3);
        assert_eq!(s.pick(1 << 3), -1);
    }
    #[test]
    fn nice_is_clamped_and_readable() {
        let mut s = Sched::new();
        s.add(0, 100);
        assert_eq!(s.nice(0), 19);
        s.set_nice(0, -100);
        assert_eq!(s.nice(0), -20);
        assert_eq!(s.nice(9), 0);
    }
    #[test]
    fn vruntime_saturates_instead_of_wrapping() {
        let mut s = Sched::new();
        s.add(0, 19);
        s.vr[0] = u64::MAX - 10;
        s.charge(0);
        assert_eq!(s.vruntime(0), u64::MAX);
    }
    #[test]
    fn many_random_operations_never_panic() {
        let mut s = Sched::new();
        let mut x: u64 = 0x9E37_79B9_7F4A_7C15;
        for _ in 0..200_000 {
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
            let slot = (x % 40) as i32 - 4;
            match (x >> 8) % 6 {
                0 => { s.add(slot, (x >> 16) as i32 % 50 - 25); }
                1 => { s.remove(slot); }
                2 => { s.charge(slot); }
                3 => { s.wake(slot); }
                4 => { s.set_nice(slot, (x >> 20) as i32); }
                _ => { s.pick((x >> 24) as u32); }
            }
        }
    }
}
