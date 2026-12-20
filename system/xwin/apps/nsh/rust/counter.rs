// Port of examples/counter/App.tsx (Copyright 2026 Longbridge,
// Apache-2.0). Use horizontal history, with an additional reset action.
use super::{
    signals::{Signal, Signals},
    ui::{Bounds, Surface, View, text, view},
};
use alloc::{string::ToString, vec::Vec};
const INK: u32 = 0x1f2328;
const MUTED: u32 = 0x57616d;
const RED: u32 = 0xcf222e;
const GREEN: u32 = 0x1f883d;

#[derive(Clone, Copy)]
enum Action {
    Change(i32),
    Reset,
}
fn button(b: Bounds, label: &str, color: u32, action: Action) -> View<Action> {
    view(b)
        .bg(color)
        .rounded(12)
        .on_press(action)
        .child(text(b, label, 20, 0xffffff))
}

pub struct Counter {
    signals: Signals,
    count: Signal,
    history: [Signal; 5],
    length: Signal,
    hits: Vec<(Bounds, Action)>,
}
impl Counter {
    pub fn new() -> Self {
        let signals = Signals::new();
        Self {
            count: signals.signal(0),
            history: core::array::from_fn(|_| signals.signal(0)),
            length: signals.signal(0),
            signals,
            hits: Vec::new(),
        }
    }

    fn dispatch(&self, action: Action) -> bool {
        let s = &self.signals;
        s.batch(|| match action {
            Action::Change(delta) => {
                let next = s.get(self.count).saturating_add(delta);
                s.set(self.count, next);
                let len = (s.get(self.length) + 1).min(5);
                for i in (1..len as usize).rev() {
                    s.set(self.history[i], s.get(self.history[i - 1]));
                }
                s.set(self.history[0], next);
                s.set(self.length, len);
            }
            Action::Reset => {
                s.set(self.count, 0);
                s.set(self.length, 0);
            }
        });
        s.take_dirty()
    }

    pub fn press(&self, x: i32, y: i32) -> bool {
        self.hits
            .iter()
            .rev()
            .find(|(b, _)| b.contains(x, y))
            .is_some_and(|(_, a)| self.dispatch(*a))
    }
    pub fn key(&self, key: i32) -> bool {
        match key {
            13 | 32 | 43 => self.dispatch(Action::Change(1)),
            45 => self.dispatch(Action::Change(-1)),
            82 | 114 => self.dispatch(Action::Reset),
            _ => false,
        }
    }
    pub fn render(&mut self, w: i32, h: i32, surface: &mut impl Surface) {
        self.hits.clear();
        if w <= 0 || h <= 0 || w > 65535 || h > 65535 {
            return;
        }
        let b = Bounds { x: 0, y: 0, w, h };
        let count = self.signals.get(self.count);
        let card = b.area(5, 16, 90, 38);
        let reset = b.area(69, 3, 26, 10);
        let mut root = view(b)
            .bg(0xf4f5f7)
            .child(text(b.area(5, 1, 54, 14), "nsh counter", 24, INK))
            .child(
                view(reset)
                    .bg(0xdfe5ed)
                    .rounded(10)
                    .on_press(Action::Reset)
                    .child(text(reset, "Reset", 15, INK)),
            )
            .child(
                view(card)
                    .bg(0xffffff)
                    .rounded(16)
                    .child(text(card.area(0, 7, 100, 22), "Current value", 15, MUTED))
                    .child(text(
                        card.area(5, 30, 90, 61),
                        count.to_string(),
                        64,
                        if count < 0 { RED } else { INK },
                    )),
            )
            .child(button(b.area(5, 59, 42, 15), "-1", RED, Action::Change(-1)))
            .child(button(
                b.area(53, 59, 42, 15),
                "+1",
                GREEN,
                Action::Change(1),
            ))
            .child(text(b.area(0, 77, 100, 10), "Recent values", 14, MUTED));
        for i in 0..self.signals.get(self.length) {
            let n = self.signals.get(self.history[i as usize]);
            root = root.child(text(b.area(5 + 18 * i, 87, 18, 11), n.to_string(), 16, INK));
        }
        root.mount(surface, &mut self.hits);
        self.signals.take_dirty();
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use core::ffi::CStr;

    #[derive(Default)]
    struct Canvas(Vec<(String, u32)>);
    impl Surface for Canvas {
        fn rect(&mut self, _: Bounds, _: i32, _: u32) {}
        fn text(&mut self, _: i32, _: i32, _: i32, color: u32, label: &CStr) {
            self.0.push((label.to_str().unwrap().to_string(), color));
        }
    }

    #[test]
    fn mount_press_resize_reset() {
        let mut app = Counter::new();
        let mut screen = Canvas::default();
        assert!(!app.press(270, 266));
        app.render(360, 400, &mut screen);
        assert!(!app.press(180, 266));
        assert!(!app.key(114));
        assert!(app.press(270, 266));
        assert_eq!(app.signals.get(app.count), 1);
        app.render(240, 220, &mut screen);
        assert!(!app.press(270, 266));
        assert!(app.press(60, 146));
        assert!(app.key(45));
        app.render(240, 220, &mut screen);
        assert!(screen.0.contains(&("-1".into(), 0xff000000 | RED)));
        assert!(app.press(190, 15));
        assert_eq!(app.signals.get(app.count), 0);
        assert_eq!(app.signals.get(app.length), 0);
        assert!(!app.key(-1));
    }

    #[test]
    fn newest_five_values_are_mounted_in_order() {
        let mut app = Counter::new();
        let mut screen = Canvas::default();
        app.render(360, 400, &mut screen);
        for key in [13, 32, 43, 43, 43, 43, 43] {
            assert!(app.key(key));
        }
        app.render(360, 400, &mut screen);
        let labels: Vec<_> = screen
            .0
            .iter()
            .rev()
            .take(5)
            .map(|e| e.0.as_str())
            .collect();
        assert_eq!(labels, ["3", "4", "5", "6", "7"]);
        assert!(app.key(114));
        assert!(!app.key(114));
    }
}
