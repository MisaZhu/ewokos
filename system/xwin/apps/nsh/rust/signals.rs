// Integer signal host, adapted from Longbridge's nsh-core/src/reactive/tests.rs
// (Copyright 2026 Longbridge, Apache-2.0). Each window owns a graph.
use super::reactive::{self, Equals, Graph, Host, Kind};
use alloc::{boxed::Box, rc::Rc};
use core::cell::{Cell, UnsafeCell};

#[derive(Clone, Copy)]
struct Window(*mut Graph<Window>);

// SAFETY: Window handles never escape this module. Graph operations run
// synchronously on one UI thread, within the lifetime of the owning Signals.
// Only the graph's own routines and short non-callback borrows access it.
unsafe impl Host for Window {
    type Value = i32;
    type Func = Rc<dyn Fn()>;
    type Equals = fn(i32, i32) -> bool;
    type Cleanup = fn();
    type Context = ();
    type Data = ();

    unsafe fn graph<'a>(self) -> &'a mut Graph<Self> {
        unsafe { &mut *self.0 }
    }
    fn empty() -> i32 {
        0
    }
    fn dup(self, v: &i32) -> i32 {
        *v
    }
    fn free(self, _: i32) {}
    fn dup_func(self, f: &Self::Func) -> Self::Func {
        f.clone()
    }
    fn free_func(self, _: Self::Func) {}
    fn dup_equals(self, e: &Self::Equals) -> Self::Equals {
        *e
    }
    fn free_equals(self, _: Self::Equals) {}
    fn call(self, f: &Self::Func, prev: i32) -> Option<i32> {
        f();
        Some(prev)
    }
    fn same(self, a: &i32, b: &i32) -> bool {
        a == b
    }
    fn truthy(self, v: &i32) -> bool {
        *v != 0
    }
    fn custom_changed(self, e: &Self::Equals, prev: i32, next: &i32) -> bool {
        !e(prev, *next)
    }
    fn run_cleanup(self, f: Self::Cleanup) {
        f()
    }
    fn free_cleanup(self, _: Self::Cleanup) {}
    fn runaway(self) {
        panic!("NSH reactive loop")
    }
}

#[derive(Clone, Copy)]
pub struct Signal(u32);

pub struct Signals {
    graph: Box<UnsafeCell<Graph<Window>>>,
    dirty: Rc<Cell<bool>>,
}

impl Signals {
    pub fn new() -> Self {
        Self {
            graph: Box::new(UnsafeCell::new(Graph::new(()))),
            dirty: Rc::new(Cell::new(false)),
        }
    }

    pub fn signal(&self, initial: i32) -> Signal {
        let h = Window(self.graph.get());
        let id = unsafe { h.graph() }.signal(initial, Equals::Default);
        // The software backend repaints the whole surface on invalidation.
        let dirty = self.dirty.clone();
        reactive::effect(
            h,
            Kind::Effect,
            Rc::new(move || {
                reactive::read(h, id);
                dirty.set(true);
            }),
            0,
        );
        Signal(id)
    }

    pub fn get(&self, signal: Signal) -> i32 {
        reactive::read(Window(self.graph.get()), signal.0)
    }

    pub fn set(&self, signal: Signal, value: i32) {
        reactive::write(Window(self.graph.get()), signal.0, value);
    }

    pub fn batch(&self, f: impl FnOnce()) {
        reactive::batch(Window(self.graph.get()), f)
    }

    pub fn take_dirty(&self) -> bool {
        self.dirty.replace(false)
    }
}
