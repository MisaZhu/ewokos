#![cfg_attr(not(test), no_std)]
extern crate alloc;
#[cfg(test)]
mod counter;
mod ffi;
#[allow(dead_code)]
mod reactive;
#[cfg(not(test))]
mod runtime;
mod signals;
#[cfg(test)]
mod ui;
mod wgsl;
