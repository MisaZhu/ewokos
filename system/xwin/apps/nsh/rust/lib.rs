#![cfg_attr(not(test), no_std)]
extern crate alloc;
mod counter;
#[cfg(not(test))]
mod ffi;
#[allow(dead_code)]
mod reactive;
#[cfg(not(test))]
mod runtime;
mod signals;
mod ui;
