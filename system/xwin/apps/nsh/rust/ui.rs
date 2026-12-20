// Small software renderer for View and Text. Fractions of the parent
// rectangle replace Taffy on freestanding targets. Labels and coordinates
// are resolved by the time the window receives a press.
use alloc::{string::String, vec::Vec};
use core::ffi::CStr;

#[derive(Clone, Copy, Debug)]
pub struct Bounds {
    pub x: i32,
    pub y: i32,
    pub w: i32,
    pub h: i32,
}
impl Bounds {
    pub fn contains(self, x: i32, y: i32) -> bool {
        x >= self.x && x < self.x + self.w && y >= self.y && y < self.y + self.h
    }
    // Percentages of this container's content box.
    pub fn area(self, x: i32, y: i32, w: i32, h: i32) -> Self {
        Self {
            x: self.x + self.w * x / 100,
            y: self.y + self.h * y / 100,
            w: self.w * w / 100,
            h: self.h * h / 100,
        }
    }
}
pub trait Surface {
    fn rect(&mut self, bounds: Bounds, radius: i32, argb: u32);
    fn text(&mut self, x: i32, y: i32, size: i32, argb: u32, label: &CStr);
}

pub struct View<A> {
    bounds: Bounds,
    background: Option<u32>,
    radius: i32,
    label: Option<(String, i32, u32)>,
    action: Option<A>,
    children: Vec<View<A>>,
}
pub fn view<A>(bounds: Bounds) -> View<A> {
    View {
        bounds,
        background: None,
        radius: 0,
        label: None,
        action: None,
        children: Vec::new(),
    }
}
pub fn text<A>(bounds: Bounds, label: impl Into<String>, size: i32, rgb: u32) -> View<A> {
    let mut node = view(bounds);
    let mut s = label.into();
    s.push('\0');
    node.label = Some((s, size, 0xff000000 | rgb));
    node
}
impl<A: Copy> View<A> {
    pub fn bg(mut self, rgb: u32) -> Self {
        self.background = Some(0xff000000 | rgb);
        self
    }
    pub fn rounded(mut self, radius: i32) -> Self {
        self.radius = radius;
        self
    }
    pub fn child(mut self, v: Self) -> Self {
        self.children.push(v);
        self
    }
    pub fn on_press(mut self, action: A) -> Self {
        self.action = Some(action);
        self
    }

    pub fn mount(&self, surface: &mut impl Surface, hits: &mut Vec<(Bounds, A)>) {
        let b = self.bounds;
        if b.w <= 0 || b.h <= 0 {
            return;
        }
        if let Some(color) = self.background {
            surface.rect(b, self.radius.min(b.w.min(b.h) / 2), color);
        }
        if let Some((s, size, color)) = &self.label {
            // Constrain long ASCII text to the available box.
            let font = (*size)
                .min(b.h)
                .min(b.w * 3 / (2 * (s.len() as i32 - 1).max(1)));
            if font >= 8
                && let Ok(label) = CStr::from_bytes_with_nul(s.as_bytes())
            {
                surface.text(b.x + b.w / 2, b.y + (b.h - font) / 2, font, *color, label);
            }
        }
        if let Some(action) = self.action {
            hits.push((b, action));
        }
        for child in &self.children {
            child.mount(surface, hits);
        }
    }
}
