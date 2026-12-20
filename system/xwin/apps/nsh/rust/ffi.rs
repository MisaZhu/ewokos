// The libx event loop owns this window. All three entry points require
// serial, non-reentrant calls on that same thread.
use super::{
    counter::Counter,
    ui::{Bounds, Surface},
};
use core::ffi::{CStr, c_char};
unsafe extern "C" {
    fn nsh_rect(x: i32, y: i32, w: i32, h: i32, radius: i32, argb: u32);
    fn nsh_text(x: i32, y: i32, size: i32, argb: u32, label: *const c_char);
}
struct XWindow;
impl Surface for XWindow {
    fn rect(&mut self, b: Bounds, radius: i32, argb: u32) {
        unsafe { nsh_rect(b.x, b.y, b.w, b.h, radius, argb) }
    }
    fn text(&mut self, x: i32, y: i32, size: i32, argb: u32, label: &CStr) {
        unsafe { nsh_text(x, y, size, argb, label.as_ptr()) }
    }
}
static mut APP: Option<Counter> = None;

#[unsafe(no_mangle)]
pub unsafe extern "C" fn nsh_render(w: i32, h: i32) {
    let state = unsafe { &mut *(&raw mut APP) };
    state
        .get_or_insert_with(Counter::new)
        .render(w, h, &mut XWindow);
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nsh_press(x: i32, y: i32) -> i32 {
    let state = unsafe { &*(&raw const APP) };
    state.as_ref().is_some_and(|app| app.press(x, y)) as i32
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nsh_key(key: i32) -> i32 {
    let state = unsafe { &*(&raw const APP) };
    state.as_ref().is_some_and(|app| app.key(key)) as i32
}
