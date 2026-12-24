// All calls are serialized by the libx UI loop. No FFI routine invokes
// JavaScript or C callbacks while borrowing a window's state.
use crate::signals::{Signal, Signals};
use alloc::vec::Vec;
use taffy::prelude::*;

#[repr(C)]
#[derive(Clone, Copy, Default, PartialEq)]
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

#[derive(Clone, Copy)]
struct Entry {
    node: NodeId,
    input: LayoutStyle,
    parent: Option<usize>,
    depth: usize,
    bounds: [i32; 4],
}
struct Scene {
    tree: TaffyTree<Size<f32>>,
    nodes: Vec<Entry>,
    // Only the prefix submitted after reset belongs to this layout.
    used: usize,
    ready: bool,
}

impl Scene {
    fn new() -> Self {
        Self {
            tree: TaffyTree::new(),
            nodes: Vec::new(),
            used: 0,
            ready: false,
        }
    }
    fn reset(&mut self) {
        self.used = 0;
        self.ready = false;
    }

    // A changed parent or a shorter input invalidates sibling lists. Rebuild
    // the validated prefix once, without keeping two Taffy trees alive.
    fn rebuild(&mut self) -> Option<()> {
        let entries = core::mem::take(&mut self.nodes);
        let count = self.used;
        *self = Self::new();
        for entry in entries.into_iter().take(count) {
            self.add(entry.parent.map_or(-1, |i| i as i32), entry.input)?;
        }
        Some(())
    }

    fn add(&mut self, parent: i32, style: LayoutStyle) -> Option<i32> {
        let index = i32::try_from(self.used).ok()?;
        let (parent, depth) = if index == 0 && parent == -1 {
            (None, 0)
        } else {
            let p = usize::try_from(parent).ok()?;
            if p >= self.used {
                return None;
            }
            (Some(p), self.nodes.get(p)?.depth + 1)
        };
        // Taffy's recursive flexbox passes run on the guest's UI stack.
        if depth > 24 {
            return None;
        }
        self.ready = false;
        let intrinsic = Size {
            width: style.text_width.max(0.0),
            height: style.text_height.max(0.0),
        };
        if let Some(entry) = self.nodes.get_mut(self.used) {
            if entry.parent == parent {
                Self::update(&mut self.tree, entry, style, index == 0)?;
                self.used += 1;
                return Some(index);
            }
            self.rebuild()?;
        }
        let node = self
            .tree
            .new_leaf_with_context(style.style(index == 0), intrinsic)
            .ok()?;
        if let Some(p) = parent {
            self.tree.add_child(self.nodes[p].node, node).ok()?;
        }
        self.nodes.push(Entry {
            node,
            input: style,
            parent,
            depth,
            bounds: [0; 4],
        });
        self.used += 1;
        Some(index)
    }

    fn update(
        tree: &mut TaffyTree<Size<f32>>,
        entry: &mut Entry,
        style: LayoutStyle,
        root: bool,
    ) -> Option<()> {
        let intrinsic = Size {
            width: style.text_width.max(0.),
            height: style.text_height.max(0.),
        };
        let previous = entry.input;
        // Both setters invalidate this node and its ancestor path.
        // Keep unaffected branches warm, even on text-only edits.
        if previous != style {
            if previous.text_width != style.text_width || previous.text_height != style.text_height
            {
                tree.set_node_context(entry.node, Some(intrinsic)).ok()?;
            }
            let old_style = LayoutStyle {
                text_width: style.text_width,
                text_height: style.text_height,
                ..previous
            };
            if old_style != style {
                tree.set_style(entry.node, style.style(root)).ok()?;
            }
            entry.input = style;
        }
        Some(())
    }

    fn compute(&mut self, width: i32, height: i32) -> Option<()> {
        self.solve(width, height, &mut 0, |_, _, _| {})
    }
    fn solve(
        &mut self,
        width: i32,
        height: i32,
        measurements: &mut i32,
        mut on_box: impl FnMut(usize, [i32; 4], [i32; 4]),
    ) -> Option<()> {
        self.ready = false;
        if self.used == 0 || width <= 0 || height <= 0 {
            return None;
        }
        if self.used != self.nodes.len() {
            self.rebuild()?;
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
                    *measurements += 1;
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
            let bounds = [
                x.saturating_add(l.location.x as i32),
                y.saturating_add(l.location.y as i32),
                l.size.width as i32,
                l.size.height as i32,
            ];
            on_box(i, entry.bounds, bounds);
            self.nodes[i].bounds = bounds;
        }
        self.ready = true;
        Some(())
    }
}

// Each surface keeps its initial and wrapped measurements independently.
// Stable keys identify nodes across moves; slots index this frame's geometry.
#[repr(C)]
#[derive(Clone, Copy)]
struct PatchRow {
    slot: u32,
    key: u32,
    parent: i32,
    style: LayoutStyle,
}
#[repr(C)]
#[derive(Clone, Copy, Default, PartialEq, Debug)]
struct PatchBox {
    slot: u32,
    bounds: [i32; 4],
}
#[repr(C)]
#[derive(Default)]
struct PatchStats {
    created: u32,
    removed: u32,
    moved: u32,
    updated: u32,
    rebuilds: u32,
    measures: u32,
}

struct Retained {
    scene: Scene,
    keys: Vec<u32>,
    // Scratch survives hot frames. Bitset validates slots without clearing N rows.
    seen: [u64; 64],
}

impl Retained {
    fn new() -> Self {
        Self {
            scene: Scene::new(),
            keys: Vec::new(),
            seen: [0; 64],
        }
    }

    fn apply(&mut self, count: usize, rows: &[PatchRow], stats: &mut PatchStats) -> Option<()> {
        let s = &mut self.scene;
        let mut structural = count != self.keys.len();
        self.seen.fill(0);
        for r in rows {
            let i = r.slot as usize;
            if i >= count
                || r.key == 0
                || (if i == 0 {
                    r.parent != -1
                } else {
                    r.parent as usize >= i
                })
            {
                return None;
            }
            let bit = 1u64 << (i % 64);
            if self.seen[i / 64] & bit != 0 {
                return None;
            }
            self.seen[i / 64] |= bit;
            structural |= self.keys.get(i) != Some(&r.key)
                || s.nodes[i].parent.map_or(-1, |p| p as i32) != r.parent;
        }
        if !structural {
            for r in rows {
                let e = &mut s.nodes[r.slot as usize];
                if e.input != r.style {
                    Scene::update(&mut s.tree, e, r.style, r.slot == 0)?;
                    stats.updated += 1;
                }
            }
            return Some(());
        }

        let mut by_slot = alloc::vec![None;count];
        for r in rows {
            by_slot[r.slot as usize] = Some(r);
        }
        let mut keys = Vec::with_capacity(count);
        for (i, r) in by_slot.iter().enumerate() {
            keys.push(match r {
                Some(r) => r.key,
                None => *self.keys.get(i)?,
            });
        }
        let mut sorted = keys.clone();
        sorted.sort_unstable();
        if sorted.windows(2).any(|p| p[0] == p[1]) {
            return None;
        }
        if self.keys.is_empty() {
            for r in by_slot {
                let r = r?;
                s.add(r.parent, r.style)?;
            }
            stats.created = count as u32;
            self.keys = keys;
            return Some(());
        }

        // Reconcile child lists by NodeId, not slot. Detach all edited lists
        // before attaching any, so even an ancestor/descendant swap stays acyclic.
        let prior = core::mem::replace(&mut self.keys, keys);
        let mut lookup: Vec<_> = prior
            .iter()
            .copied()
            .enumerate()
            .map(|(i, k)| (k, i))
            .collect();
        lookup.sort_unstable();
        let old = core::mem::replace(&mut s.nodes, Vec::with_capacity(count));
        self.seen.fill(0); // Reuse the slot bitmap to mark new parents.
        for (i, r) in by_slot.into_iter().enumerate() {
            let parent = match r {
                Some(r) => usize::try_from(r.parent).ok(),
                None => old.get(i)?.parent,
            };
            let depth = match parent {
                Some(p) => s.nodes.get(p)?.depth + 1,
                None => 0,
            };
            if depth > 24 {
                return None;
            }
            let mut entry = if let Ok(pos) = lookup.binary_search_by_key(&self.keys[i], |v| v.0) {
                let j = lookup[pos].1;
                let mut e = old[j];
                let input = r.map_or(e.input, |v| v.style);
                if e.parent.is_none() != parent.is_none() {
                    s.tree.set_style(e.node, input.style(i == 0)).ok()?;
                }
                if e.input != input {
                    Scene::update(&mut s.tree, &mut e, input, i == 0)?;
                    stats.updated += 1;
                }
                if j != i
                    || e.parent != parent
                    || e.parent.map(|p| prior[p]) != parent.map(|p| self.keys[p])
                {
                    stats.moved += 1;
                    e.bounds = [i32::MIN; 4];
                }
                e
            } else {
                let input = r?.style;
                let intrinsic = Size {
                    width: input.text_width.max(0.),
                    height: input.text_height.max(0.),
                };
                let node = s
                    .tree
                    .new_leaf_with_context(input.style(i == 0), intrinsic)
                    .ok()?;
                stats.created += 1;
                Entry {
                    node,
                    input,
                    parent,
                    depth,
                    bounds: [i32::MIN; 4],
                }
            };
            entry.parent = parent;
            entry.depth = depth;
            if let Some(p) = parent {
                self.seen[p / 64] |= 1u64 << (p % 64);
            }
            s.nodes.push(entry);
        }
        for (i, k) in prior.iter().enumerate() {
            if sorted.binary_search(k).is_err() {
                s.tree.remove(old[i].node).ok()?;
                stats.removed += 1;
            }
        }
        // Taffy 0.16 skips compute_oof_layout for leaves, but its rounding
        // pass still follows the cached hoisted children. If the last absolute
        // child was removed or reparented, replace just this stale owner.
        // Keep its key and previous bounds so output remains a sparse diff.
        let mut children = alloc::vec![Vec::new();count];
        for (i, e) in s.nodes.iter_mut().enumerate() {
            if self.seen[i / 64] & (1u64 << (i % 64)) == 0
                && !s.tree.hoisted_children(e.node).ok()?.is_empty()
            {
                s.tree.remove(e.node).ok()?;
                let intrinsic = Size {
                    width: e.input.text_width.max(0.),
                    height: e.input.text_height.max(0.),
                };
                e.node = s
                    .tree
                    .new_leaf_with_context(e.input.style(i == 0), intrinsic)
                    .ok()?;
                stats.removed += 1;
                stats.created += 1;
            }
            if let Some(p) = e.parent {
                children[p].push(e.node);
            }
        }
        use taffy::TraversePartialTree;
        for (e, list) in s.nodes.iter().zip(&mut children) {
            if s.tree.child_count(e.node) == list.len()
                && s.tree.child_ids(e.node).eq(list.iter().copied())
            {
                list.clear();
            } else {
                s.tree.set_children(e.node, &[]).ok()?;
            }
        }
        for (e, list) in s.nodes.iter().zip(&children) {
            if !list.is_empty() {
                s.tree.set_children(e.node, list).ok()?;
            }
        }
        s.used = count;
        Some(())
    }
}

const SURFACES: usize = 12;
static mut RETAINED: [[Option<Retained>; 2]; SURFACES] = [const { [None, None] }; SURFACES];

#[unsafe(no_mangle)]
unsafe extern "C" fn layout_release(surface: u32) {
    if let Some(bank) = unsafe { &mut *(&raw mut RETAINED) }.get_mut(surface as usize) {
        *bank = [None, None];
    }
}

#[unsafe(no_mangle)]
unsafe extern "C" fn layout_patch(
    surface: u32,
    pass: u32,
    width: i32,
    height: i32,
    count: u32,
    full: u32,
    rows: *const PatchRow,
    nrows: u32,
    out: *mut PatchBox,
    stats: *mut PatchStats,
) -> i32 {
    let Some(bank) = unsafe { &mut *(&raw mut RETAINED) }
        .get_mut(surface as usize)
        .and_then(|b| b.get_mut(pass as usize))
    else {
        return -1;
    };
    if !(1..=4096).contains(&count)
        || nrows > count
        || full > 1
        || (full == 1 && nrows != count)
        || width <= 0
        || height <= 0
        || (nrows > 0 && rows.is_null())
        || out.is_null()
        || stats.is_null()
    {
        return -1;
    }
    let rows = if nrows == 0 {
        &[]
    } else {
        unsafe { core::slice::from_raw_parts(rows, nrows as usize) }
    };
    let mut st = PatchStats::default();
    let mut state = bank.take();
    if full != 0 {
        st.rebuilds = u32::from(state.is_some());
        drop(state.take());
        state = Some(Retained::new());
    }
    // If validation or solving fails, discard this pass only. A partial
    // mutation can never become the base for a subsequent delta.
    let Some(mut state) = state else { return -1 };
    if state.apply(count as usize, rows, &mut st).is_none() {
        return -1;
    }
    let mut changed = 0usize;
    let mut measurements = 0;
    // P4_COMPUTE_BEGIN
    let solved = state
        .scene
        .solve(width, height, &mut measurements, |i, old, bounds| {
            if full != 0 || old != bounds {
                unsafe {
                    out.add(changed).write(PatchBox {
                        slot: i as u32,
                        bounds,
                    })
                };
                changed += 1;
            }
        });
    // P4_COMPUTE_END
    if solved.is_none() {
        return -1;
    }
    st.measures = measurements as u32;
    unsafe { stats.write(st) };
    *bank = Some(state);
    changed as i32
}

struct Versions {
    signals: Signals,
    ids: Vec<Signal>,
}

static mut SCENE: Option<Scene> = None;
static mut VERSIONS: Option<Versions> = None;

#[unsafe(no_mangle)]
unsafe extern "C" fn layout_reset() {
    if let Some(scene) = unsafe { &mut *(&raw mut SCENE) } {
        scene.reset();
    }
}

#[unsafe(no_mangle)]
unsafe extern "C" fn layout_legacy_clear() {
    unsafe {
        SCENE = None;
    }
}

#[unsafe(no_mangle)]
unsafe extern "C" fn layout_clear() {
    unsafe {
        layout_legacy_clear();
        for b in &mut *(&raw mut RETAINED) {
            *b = [None, None];
        }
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
    fn retained_layout_matches_fresh_tree_after_edits() {
        let mut tree = Scene::new();
        let mut rows = [
            (-1, LayoutStyle::default()),
            (
                0,
                LayoutStyle {
                    row: 1,
                    ..Default::default()
                },
            ),
            (
                1,
                LayoutStyle {
                    text_width: 40.,
                    text_height: 12.,
                    ..Default::default()
                },
            ),
            (
                1,
                LayoutStyle {
                    width: 20.,
                    height: 12.,
                    ..Default::default()
                },
            ),
            (
                0,
                LayoutStyle {
                    width: 10.,
                    height: 20.,
                    ..Default::default()
                },
            ),
        ];
        for step in 0..8 {
            tree.reset();
            assert!(tree.compute(320, 180).is_none());
            match step {
                2 => rows[2].1.text_width = 96.,
                3 => rows[2].1.height = 25.,
                4 => rows[3].0 = 0,
                7 => rows[1].1.row = -2,
                _ => {}
            }
            let mut fresh = Scene::new();
            let count = if step == 5 { 3 } else { rows.len() };
            for &(parent, style) in &rows[..count] {
                assert_eq!(tree.add(parent, style), fresh.add(parent, style));
            }
            if (1..=3).contains(&step) {
                assert!(!tree.tree.dirty(tree.nodes[4].node).unwrap());
                assert_eq!(tree.tree.dirty(tree.nodes[0].node).unwrap(), step != 1);
            }
            let width = if step == 6 { 420 } else { 320 };
            tree.compute(width, 180).unwrap();
            fresh.compute(width, 180).unwrap();
            assert_eq!(tree.nodes.len(), count);
            for (a, b) in tree.nodes.iter().zip(&fresh.nodes) {
                assert_eq!(a.bounds, b.bounds);
            }
        }
    }

    static FFI_LOCK: std::sync::Mutex<()> = std::sync::Mutex::new(());
    fn row(slot: u32, key: u32, parent: i32) -> PatchRow {
        PatchRow {
            slot,
            key,
            parent,
            style: LayoutStyle {
                row: 1,
                text_width: (key + 10) as f32,
                text_height: 15.,
                ..Default::default()
            },
        }
    }
    fn patch(
        surface: u32,
        pass: u32,
        count: u32,
        full: bool,
        rows: &[PatchRow],
    ) -> Option<(Vec<PatchBox>, PatchStats)> {
        let mut stats = PatchStats::default();
        let mut out = vec![PatchBox::default(); count as usize];
        let n = unsafe {
            layout_patch(
                surface,
                pass,
                640,
                240,
                count,
                u32::from(full),
                rows.as_ptr(),
                rows.len() as u32,
                out.as_mut_ptr(),
                &mut stats,
            )
        };
        if n < 0 {
            return None;
        }
        out.truncate(n as usize);
        Some((out, stats))
    }
    #[test]
    fn pause_removes_last_absolute_children_without_stale_rounding() {
        let mut retained = Retained::new();
        let mut rows = [
            row(0, 1, -1),
            row(1, 2, 0),
            row(2, 3, 0),
            row(3, 4, 2),
            row(4, 5, 2),
        ];
        rows[3].style.absolute = 1.;
        rows[4].style.absolute = 1.;
        for _ in 0..3 {
            retained
                .apply(5, &rows, &mut PatchStats::default())
                .unwrap();
            retained.scene.compute(640, 240).unwrap();
            let ids: Vec<_> = retained.scene.nodes.iter().map(|n| n.node).collect();
            assert_eq!(
                retained.scene.tree.hoisted_children(ids[2]).unwrap().len(),
                2
            );

            let mut stats = PatchStats::default();
            retained.apply(3, &[], &mut stats).unwrap();
            retained.scene.compute(640, 240).unwrap();
            assert_eq!((stats.created, stats.removed, stats.rebuilds), (1, 3, 0));
            let mut fresh = Scene::new();
            for r in &rows[..3] {
                fresh.add(r.parent, r.style).unwrap();
            }
            fresh.compute(640, 240).unwrap();
            for (i, n) in retained.scene.nodes.iter().enumerate() {
                assert_eq!(n.bounds, fresh.nodes[i].bounds);
                assert_eq!(n.node == ids[i], i != 2);
            }
        }
    }

    #[test]
    fn stable_keys_reparent_reorder_and_edit_match_fresh() {
        let _lock = FFI_LOCK.lock().unwrap();
        unsafe {
            layout_clear();
        }
        let mut boxes = Vec::new();
        let mut last: Vec<PatchRow> = Vec::new();
        for (frame, parents) in [
            &[(1, -1), (2, 0), (3, 1), (4, 1), (5, 0), (6, 4)][..],
            &[(1, -1), (2, 0), (3, 1), (4, 1), (5, 0), (6, 4)],
            &[(1, -1), (2, 0), (4, 1), (3, 1), (5, 0), (6, 4)],
            &[(1, -1), (2, 0), (4, 1), (3, 1), (5, 0)],
            &[(1, -1), (2, 0), (4, 1), (3, 1), (5, 0), (7, 4)],
            &[(1, -1), (2, 0), (4, 1), (5, 0), (3, 3), (7, 3)],
            &[(1, -1), (4, 0), (2, 1), (5, 0), (3, 3), (7, 3)],
            &[(4, -1), (1, 0), (2, 1), (5, 0), (3, 3), (7, 3)],
            &[(4, -1), (8, 0), (1, 0), (2, 2), (5, 0), (3, 4), (7, 4)],
            &[(4, -1), (8, 0), (1, 0), (2, 2), (5, 0), (3, 4), (7, 4)],
        ]
        .iter()
        .enumerate()
        {
            let mut rows: Vec<_> = parents
                .iter()
                .enumerate()
                .map(|(i, &(k, p))| row(i as u32, k, p))
                .collect();
            if frame == 1 {
                rows[2].style.text_width = 70.;
            }
            if frame == 9 {
                rows[0].style.row = -3;
            }
            let delta: Vec<_> = rows
                .iter()
                .copied()
                .filter(|r| {
                    last.get(r.slot as usize).is_none_or(|old| {
                        old.key != r.key || old.parent != r.parent || old.style != r.style
                    })
                })
                .collect();
            let (changes, stats) = patch(0, 0, rows.len() as u32, frame == 0, &delta).unwrap();
            assert_eq!(stats.rebuilds, 0);
            assert_eq!(
                stats.created as usize,
                rows.iter()
                    .filter(|r| !last.iter().any(|e| e.key == r.key))
                    .count()
            );
            assert_eq!(
                stats.removed as usize,
                last.iter()
                    .filter(|r| !rows.iter().any(|e| e.key == r.key))
                    .count()
            );
            if frame == 1 {
                assert!(changes.len() > 1);
            }
            if frame == 3 {
                assert!(delta.is_empty());
            }
            boxes.resize(rows.len(), [0; 4]);
            for b in changes {
                boxes[b.slot as usize] = b.bounds;
            }
            let mut reference = Scene::new();
            for r in &rows {
                reference.add(r.parent, r.style).unwrap();
            }
            reference.compute(640, 240).unwrap();
            assert_eq!(
                boxes,
                reference.nodes.iter().map(|e| e.bounds).collect::<Vec<_>>(),
                "frame {}",
                frame
            );
            last = rows;
        }
        unsafe {
            layout_clear();
        }
    }
    #[test]
    fn independent_passes_surface_release_and_bad_deltas() {
        let _lock = FFI_LOCK.lock().unwrap();
        unsafe {
            layout_clear();
        }
        let rows = [row(0, 1, -1), row(1, 2, 0)];
        for i in [0, 11] {
            for j in [0, 1] {
                let mut input = rows;
                input[1].style.text_height = (10 + i + j) as f32;
                let (out, stats) = patch(i, j, 2, true, &input).unwrap();
                assert_eq!(out.len(), 2);
                assert_eq!(stats.created, 2);
            }
        }
        unsafe {
            layout_legacy_clear();
            layout_release(11);
        }
        for j in [0, 1] {
            assert!(patch(11, j, 2, false, &[]).is_none());
            let (out, st) = patch(0, j, 2, false, &[]).unwrap();
            assert!(out.is_empty());
            assert_eq!(st.measures, 0);
        }
        for bad in [
            &[row(1, 1, 0)][..],
            &[row(1, 2, 1)],
            &[row(1, 2, 0), row(1, 2, 0)],
            &[row(1, 0, 0)],
            &[row(2, 3, 1)],
        ] {
            assert!(patch(0, 0, 2, false, bad).is_none());
            assert!(patch(0, 0, 2, false, &[]).is_none());
            assert_eq!(patch(0, 0, 2, true, &rows).unwrap().0.len(), 2);
            assert!(patch(0, 1, 2, false, &[]).unwrap().0.is_empty());
        }
        assert!(patch(12, 0, 2, true, &rows).is_none());
        assert!(patch(0, 2, 2, true, &rows).is_none());
        unsafe {
            layout_clear();
        }
        assert!(patch(0, 0, 2, false, &[]).is_none());
    }

    #[test]
    fn window_lifecycle_keeps_signals_across_layout_resets() {
        let _lock = FFI_LOCK.lock().unwrap();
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
            assert_eq!(layout_compute(80, 60), -1);
            assert_eq!(layout_add(-1, &style), 0);
            assert_eq!(layout_add(1, &style), -1);
            layout_clear();
            assert_eq!(layout_compute(80, 60), -1);
            signal_reset();
            assert_eq!(signal_touch(id), -1);
        }
    }
}
