// All calls are serialized by the libx UI loop. No FFI routine invokes
// JavaScript or C callbacks while borrowing a window's state.
use crate::signals::{Signal, Signals};
use alloc::vec::Vec;
use taffy::prelude::*;

#[repr(C)]
#[derive(Clone, Copy, Default)]
struct LayoutStyle {
    row: i32,
    align: i32,
    justify: i32,
    flex: f32,
    gap: f32,
    left: f32,
    right: f32,
    top: f32,
    bottom: f32,
    width: f32,
    height: f32,
    text_width: f32,
    text_height: f32,
    ml: f32,
    mr: f32,
    mt: f32,
    mb: f32,
    minw: f32,
    minh: f32,
    maxw: f32,
    maxh: f32,
    absolute: f32,
    x1: f32,
    x2: f32,
    y1: f32,
    y2: f32,
    scroll: f32,
    wrap: f32,
}

impl LayoutStyle {
    fn style(self, root: bool) -> Style {
        let dim = |v: f32| {
            if root {
                percent(1.0)
            } else if v < 0.0 {
                percent(-v / 100.0)
            } else if v > 0.0 {
                length(v)
            } else {
                auto()
            }
        };
        let limit = |v: f32| if v > 0. { length(v) } else { auto() };
        let edge = |v: f32| if v == -32768. { auto() } else { length(v) };
        let constrained = self.scroll != 0. || self.flex > 0.;
        let grid = (-32..=-1).contains(&self.row);
        Style {
            display: if grid { Display::Grid } else { Display::Flex },
            grid_template_columns: if grid {
                evenly_sized_tracks((-self.row) as u16)
            } else {
                Vec::new()
            },
            position: if self.absolute != 0. {
                Position::Absolute
            } else {
                Position::Relative
            },
            inset: if self.absolute != 0. {
                Rect {
                    left: edge(self.x1),
                    right: edge(self.x2),
                    top: edge(self.y1),
                    bottom: edge(self.y2),
                }
            } else {
                Rect::auto()
            },
            margin: Rect {
                left: length(self.ml),
                right: length(self.mr),
                top: length(self.mt),
                bottom: length(self.mb),
            },
            flex_wrap: if self.wrap != 0. {
                FlexWrap::Wrap
            } else {
                FlexWrap::NoWrap
            },
            flex_shrink: if constrained { 1. } else { 0. },
            min_size: Size {
                width: if constrained {
                    length(self.minw)
                } else {
                    limit(self.minw)
                },
                height: if constrained {
                    length(self.minh)
                } else {
                    limit(self.minh)
                },
            },
            max_size: Size {
                width: limit(self.maxw),
                height: limit(self.maxh),
            },
            flex_direction: if self.row == 2 {
                FlexDirection::RowReverse
            } else if self.row != 0 {
                FlexDirection::Row
            } else {
                FlexDirection::Column
            },
            flex_grow: self.flex.max(0.0),
            flex_basis: if self.flex > 0.0 { length(0.0) } else { auto() },
            align_items: match self.align {
                1 => AlignItems::FLEX_START,
                2 => AlignItems::CENTER,
                3 => AlignItems::FLEX_END,
                _ => AlignItems::STRETCH,
            },
            justify_content: match self.justify {
                2 => JustifyContent::CENTER,
                3 => JustifyContent::FLEX_END,
                4 => JustifyContent::SPACE_BETWEEN,
                5 => JustifyContent::SPACE_AROUND,
                6 => JustifyContent::SPACE_EVENLY,
                _ => JustifyContent::FLEX_START,
            },
            size: Size {
                width: dim(self.width),
                height: dim(self.height),
            },
            padding: Rect {
                left: length(self.left.max(0.0)),
                right: length(self.right.max(0.0)),
                top: length(self.top.max(0.0)),
                bottom: length(self.bottom.max(0.0)),
            },
            gap: Size {
                width: length(self.gap.max(0.0)),
                height: length(self.gap.max(0.0)),
            },
            ..Default::default()
        }
    }
}

struct Entry {
    node: NodeId,
    parent: Option<usize>,
    depth: usize,
    bounds: [i32; 4],
}
struct Scene {
    tree: TaffyTree<Size<f32>>,
    nodes: Vec<Entry>,
    ready: bool,
}

impl Scene {
    fn new() -> Self {
        Self {
            tree: TaffyTree::new(),
            nodes: Vec::new(),
            ready: false,
        }
    }
    fn add(&mut self, parent: i32, style: LayoutStyle) -> Option<i32> {
        let index = i32::try_from(self.nodes.len()).ok()?;
        let (parent, depth) = if index == 0 && parent == -1 {
            (None, 0)
        } else {
            let p = usize::try_from(parent).ok()?;
            (Some(p), self.nodes.get(p)?.depth + 1)
        };
        // Taffy's recursive flexbox passes run on the guest's UI stack.
        if depth > 24 {
            return None;
        }
        self.ready = false;
        let node = self
            .tree
            .new_leaf_with_context(
                style.style(index == 0),
                Size {
                    width: style.text_width.max(0.0),
                    height: style.text_height.max(0.0),
                },
            )
            .ok()?;
        if let Some(p) = parent {
            self.tree.add_child(self.nodes[p].node, node).ok()?;
        }
        self.nodes.push(Entry {
            node,
            parent,
            depth,
            bounds: [0; 4],
        });
        Some(index)
    }

    fn compute(&mut self, width: i32, height: i32) -> Option<()> {
        self.ready = false;
        if width <= 0 || height <= 0 {
            return None;
        }
        let viewport = Size {
            width: AvailableSpace::Definite(width as f32),
            height: AvailableSpace::Definite(height as f32),
        };
        self.tree
            .compute_layout_with_measure(
                self.nodes.first()?.node,
                viewport,
                |inputs, _, context, style| {
                    let intrinsic = context.copied().unwrap_or_default();
                    taffy::compute_leaf_layout(
                        inputs,
                        style,
                        |_, _| 0.0,
                        |known, _| Size {
                            width: known.width.unwrap_or(intrinsic.width),
                            height: known.height.unwrap_or(intrinsic.height),
                        },
                    )
                },
            )
            .ok()?;
        // Insertion order is parent-first. Convert Taffy-relative coordinates
        // once here, then painting and hit testing share the same rectangles.
        for i in 0..self.nodes.len() {
            let entry = &self.nodes[i];
            let l = self.tree.layout(entry.node).ok()?;
            let [x, y, _, _] = entry.parent.map_or([0; 4], |p| self.nodes[p].bounds);
            self.nodes[i].bounds = [
                x.saturating_add(l.location.x as i32),
                y.saturating_add(l.location.y as i32),
                l.size.width as i32,
                l.size.height as i32,
            ];
        }
        self.ready = true;
        Some(())
    }
}

struct Versions {
    signals: Signals,
    ids: Vec<Signal>,
}

static mut SCENE: Option<Scene> = None;
static mut VERSIONS: Option<Versions> = None;

#[unsafe(no_mangle)]
unsafe extern "C" fn layout_reset() {
    unsafe {
        SCENE = None;
    }
}

#[unsafe(no_mangle)]
unsafe extern "C" fn layout_add(parent: i32, style: *const LayoutStyle) -> i32 {
    let Some(style) = (unsafe { style.as_ref() }) else {
        return -1;
    };
    let state = unsafe { &mut *(&raw mut SCENE) };
    state
        .get_or_insert_with(Scene::new)
        .add(parent, *style)
        .unwrap_or(-1)
}

#[unsafe(no_mangle)]
unsafe extern "C" fn layout_compute(width: i32, height: i32) -> i32 {
    let state = unsafe { &mut *(&raw mut SCENE) };
    state
        .as_mut()
        .and_then(|scene| scene.compute(width, height))
        .map_or(-1, |_| 0)
}

#[unsafe(no_mangle)]
unsafe extern "C" fn layout_get(
    id: i32,
    x: *mut i32,
    y: *mut i32,
    w: *mut i32,
    h: *mut i32,
) -> i32 {
    let state = unsafe { &*(&raw const SCENE) };
    let Some(entry) = state
        .as_ref()
        .filter(|s| s.ready)
        .and_then(|s| s.nodes.get(id as usize))
    else {
        return -1;
    };
    if x.is_null() || y.is_null() || w.is_null() || h.is_null() {
        return -1;
    }
    unsafe {
        [*x, *y, *w, *h] = entry.bounds;
    }
    0
}

#[unsafe(no_mangle)]
unsafe extern "C" fn signal_reset() {
    unsafe {
        VERSIONS = None;
    }
}

#[unsafe(no_mangle)]
unsafe extern "C" fn signal_new() -> i32 {
    let state = unsafe { &mut *(&raw mut VERSIONS) };
    let versions = state.get_or_insert_with(|| Versions {
        signals: Signals::new(),
        ids: Vec::new(),
    });
    let Ok(id) = i32::try_from(versions.ids.len()) else {
        return -1;
    };
    versions.ids.push(versions.signals.signal(0));
    id
}

#[unsafe(no_mangle)]
unsafe extern "C" fn signal_touch(id: i32) -> i32 {
    let Some(v) = (unsafe { &*(&raw const VERSIONS) }).as_ref() else {
        return -1;
    };
    let Some(&key) = v.ids.get(id as usize) else {
        return -1;
    };
    v.signals
        .batch(|| v.signals.set(key, v.signals.get(key).wrapping_add(1)));
    0
}

#[unsafe(no_mangle)]
unsafe extern "C" fn signal_dirty() -> i32 {
    let state = unsafe { &*(&raw const VERSIONS) };
    state.as_ref().is_some_and(|v| v.signals.take_dirty()) as i32
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn taffy_centers_buttons_with_measured_text_and_reflows() {
        let mut tree = Scene::new();
        let root = tree
            .add(
                -1,
                LayoutStyle {
                    left: 24.,
                    right: 24.,
                    top: 64.,
                    ..Default::default()
                },
            )
            .unwrap();
        let row = tree
            .add(
                root,
                LayoutStyle {
                    row: 1,
                    gap: 12.,
                    justify: 2,
                    ..Default::default()
                },
            )
            .unwrap();
        for _ in 0..2 {
            let button = tree
                .add(
                    row,
                    LayoutStyle {
                        align: 2,
                        left: 24.,
                        right: 24.,
                        top: 12.,
                        bottom: 12.,
                        ..Default::default()
                    },
                )
                .unwrap();
            tree.add(
                button,
                LayoutStyle {
                    text_width: 22.,
                    text_height: 20.,
                    ..Default::default()
                },
            )
            .unwrap();
        }
        tree.compute(360, 480).unwrap();
        assert_eq!(tree.nodes[0].bounds, [0, 0, 360, 480]);
        assert_eq!(tree.nodes[2].bounds, [104, 64, 70, 44]);
        assert_eq!(tree.nodes[3].bounds, [128, 76, 22, 20]);
        assert_eq!(tree.nodes[4].bounds, [186, 64, 70, 44]);
        tree.compute(460, 500).unwrap();
        assert_eq!(tree.nodes[5].bounds, [260, 76, 22, 20]);
    }

    #[test]
    fn equal_grid_tracks_keep_child_ids_and_reflow() {
        let mut tree = Scene::new();
        let root = tree
            .add(
                -1,
                LayoutStyle {
                    row: -2,
                    gap: 8.,
                    ..Default::default()
                },
            )
            .unwrap();
        for _ in 0..3 {
            tree.add(root, LayoutStyle::default()).unwrap();
        }
        tree.compute(208, 108).unwrap();
        assert_eq!(tree.nodes[1].bounds, [0, 0, 100, 50]);
        assert_eq!(tree.nodes[2].bounds, [108, 0, 100, 50]);
        assert_eq!(tree.nodes[3].bounds, [0, 58, 100, 50]);
        tree.compute(408, 108).unwrap();
        assert_eq!(tree.nodes[2].bounds, [208, 0, 200, 50]);
    }

    #[test]
    fn window_lifecycle_keeps_signals_across_layout_resets() {
        // This is the only test borrowing the FFI globals.
        unsafe {
            signal_reset();
            assert_eq!(signal_dirty(), 0);
            let id = signal_new();
            assert_eq!(signal_dirty(), 1);
            layout_reset();
            let style = LayoutStyle::default();
            assert_eq!(layout_add(0, &style), -1);
            assert_eq!(layout_add(-1, &style), 0);
            assert_eq!(layout_add(-1, &style), -1);
            assert_eq!(layout_compute(80, 60), 0);
            let (mut x, mut y, mut w, mut h) = (0, 0, 0, 0);
            assert_eq!(layout_get(0, &mut x, &mut y, &mut w, &mut h), 0);
            assert_eq!((x, y, w, h), (0, 0, 80, 60));
            layout_reset();
            assert_eq!(layout_get(0, &mut x, &mut y, &mut w, &mut h), -1);
            assert_eq!(signal_dirty(), 0);
            assert_eq!(signal_touch(id), 0);
            assert_eq!(signal_dirty(), 1);
            signal_reset();
            assert_eq!(signal_touch(id), -1);
        }
    }
}
