//! Bindings to the host's C drawing/window API (kernel.h) plus thin safe wrappers.
use std::ffi::CString;
use std::os::raw::{c_char, c_int};
#[repr(C)]
#[derive(Default, Clone, Copy)]
pub struct Event {
    pub kind: c_int,
    pub a: c_int,
    pub b: c_int,
    pub c: c_int,
}
pub const EV_KEY: i32 = 1;
pub const EV_MOUSE_DOWN: i32 = 2;
pub const EV_CLOSE: i32 = 4;
pub const EV_MOUSE_MOVE: i32 = 5;
pub const KEY_UP: i32 = 0x82;
pub const KEY_DOWN: i32 = 0x83;
pub const CORNER_ALL: i32 = 15;
pub const FACE_BODY: i32 = 0;
pub const FACE_BOLD: i32 = 1;
pub const FACE_LARGE: i32 = 2;
extern "C" {
    fn gfx_rect(x: c_int, y: c_int, w: c_int, h: c_int, c: u32);
    fn gfx_rrect(
        x: c_int,
        y: c_int,
        w: c_int,
        h: c_int,
        r: c_int,
        color: u32,
        alpha: c_int,
        corners: c_int,
    );
    fn gfx_rrect_ring(
        x: c_int,
        y: c_int,
        w: c_int,
        h: c_int,
        r: c_int,
        thick: c_int,
        color: u32,
        alpha: c_int,
    );
    fn gfx_line(x0: c_int, y0: c_int, x1: c_int, y1: c_int, color: u32, alpha: c_int);
    fn gfx_text_aa(x: c_int, y: c_int, s: *const c_char, color: u32, face: c_int);
    fn gfx_text_width(s: *const c_char, face: c_int) -> c_int;
    fn gfx_target(buf: *mut u32, w: u32, h: u32);
    fn gui_ext_open(name: *const c_char, title: *const c_char, w: c_int, h: c_int) -> c_int;
    fn gui_ext_canvas(s: c_int, w: *mut c_int, h: *mut c_int) -> *mut u32;
    fn gui_ext_event(s: c_int, e: *mut Event) -> bool;
    fn gui_ext_dirty();
    fn gui_ext_close(s: c_int);
    fn gui_ext_max_w() -> c_int;
    fn gui_ext_max_h() -> c_int;
    fn gui_accent(which: c_int) -> c_int;
    fn jpeg_dims(data: *const u8, len: usize, w: *mut c_int, h: *mut c_int) -> bool;
    fn jpeg_decode(data: *const u8, len: usize, out: *mut u32, ow: c_int, oh: c_int) -> bool;
}
fn cs(s: &str) -> CString {
    CString::new(s.replace('\0', " ")).unwrap_or_default()
}
pub fn rect(x: i32, y: i32, w: i32, h: i32, c: u32) {
    unsafe { gfx_rect(x, y, w, h, c) }
}
pub fn rrect(x: i32, y: i32, w: i32, h: i32, r: i32, c: u32, alpha: i32) {
    unsafe { gfx_rrect(x, y, w, h, r, c, alpha, CORNER_ALL) }
}
pub fn ring(x: i32, y: i32, w: i32, h: i32, r: i32, thick: i32, c: u32) {
    unsafe { gfx_rrect_ring(x, y, w, h, r, thick, c, 255) }
}
pub fn line(x0: i32, y0: i32, x1: i32, y1: i32, c: u32) {
    unsafe { gfx_line(x0, y0, x1, y1, c, 255) }
}
pub fn text(x: i32, y: i32, s: &str, c: u32, face: i32) {
    let t = cs(s);
    unsafe { gfx_text_aa(x, y, t.as_ptr(), c, face) }
}
pub fn text_w(s: &str, face: i32) -> i32 {
    let t = cs(s);
    unsafe { gfx_text_width(t.as_ptr(), face) }
}
pub fn target(buf: *mut u32, w: i32, h: i32) {
    unsafe { gfx_target(buf, w as u32, h as u32) }
}
pub fn open(name: &str, title: &str, w: i32, h: i32) -> i32 {
    let (a, b) = (cs(name), cs(title));
    unsafe { gui_ext_open(a.as_ptr(), b.as_ptr(), w, h) }
}
/// (pixels, width, height); null when the window is gone.
pub fn canvas(slot: i32) -> (*mut u32, i32, i32) {
    let (mut w, mut h) = (0, 0);
    let p = unsafe { gui_ext_canvas(slot, &mut w, &mut h) };
    (p, w, h)
}
pub fn alive(slot: i32) -> bool {
    unsafe { !gui_ext_canvas(slot, std::ptr::null_mut(), std::ptr::null_mut()).is_null() }
}
pub fn next_event(slot: i32) -> Option<Event> {
    let mut e = Event::default();
    if unsafe { gui_ext_event(slot, &mut e) } {
        Some(e)
    } else {
        None
    }
}
pub fn dirty() {
    unsafe { gui_ext_dirty() }
}
pub fn close(slot: i32) {
    unsafe { gui_ext_close(slot) }
}
pub fn max_size() -> (i32, i32) {
    unsafe { (gui_ext_max_w(), gui_ext_max_h()) }
}
/// Decode a baseline JPEG of exactly w x h into 0x00RRGGBB pixels.
pub fn decode_jpeg(data: &[u8], w: i32, h: i32) -> Option<Vec<u32>> {
    let (mut dw, mut dh) = (0, 0);
    unsafe {
        if !jpeg_dims(data.as_ptr(), data.len(), &mut dw, &mut dh) || dw != w || dh != h {
            return None;
        }
    }
    let mut out = vec![0u32; (w * h) as usize];
    if unsafe { jpeg_decode(data.as_ptr(), data.len(), out.as_mut_ptr(), w, h) } {
        Some(out)
    } else {
        None
    }
}
/// Theme token from the desktop's theme engine (0 accent, 1 on-accent, 2 light accent, 3/4 harmony partners, 5.. surfaces/text; see theme_engine.h).
pub fn tok(i: i32) -> u32 {
    unsafe { gui_accent(i) as u32 & 0xFF_FFFF }
}
