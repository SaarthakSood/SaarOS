//! The only C symbols the SaarOS host links against (host.c: hexo_poll + hexo_ui_pump every frame; gui.c: hexo_ui_open from the launcher).
use std::os::raw::c_int;
#[no_mangle]
pub extern "C" fn hexo_poll() -> c_int {
    crate::update::poll();
    crate::engine::poll() as c_int
}
#[no_mangle]
pub extern "C" fn hexo_ui_pump() {
    crate::ui::pump()
}
#[no_mangle]
pub extern "C" fn hexo_ui_open() {
    crate::ui::open()
}
