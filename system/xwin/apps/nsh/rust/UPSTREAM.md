# Native Shell for EwokOS

Source: [longbridge/nsh v0.10.1](https://github.com/longbridge/nsh/tree/b799cb02bf7b01ffec81b2d2df6b42fee56f9b74).
Copyright 2026 Longbridge. The upstream Apache 2.0 license is in
[LICENSE-APACHE](LICENSE-APACHE).

* `reactive.rs` and `reactive/tests.rs` come from `crates/nsh-core/src/`.
  The port uses core and alloc in place of std, BTreeMap and BTreeSet in
  place of rustc-hash, and prints debug warnings only in host tests.
  The scheduler, arena, effects, equality checks and batching run locally.
* `signals.rs` adapts the upstream test host for a single-threaded window.
  Each integer signal has a render effect. A batch of changes invalidates
  the surface, and equal writes leave it alone.
* `ffi.rs` and `layout.h` expose layout and signal versioning to the
  single-threaded QuickJS bridge. Values live in JS. Rust tracks version
  changes and invalidates the window. Resetting layout preserves signals.
* Cargo locks [Taffy 0.16.0](https://github.com/DioxusLabs/taffy/tree/497de49c200daee81a18ce627bec98d5340ae57a)
  to the version in Native Shell's Cargo.lock. The EwokOS build uses
  `no_std` with `alloc` and the Taffy tree API. The bridge maps flexbox
  styles and intrinsic label sizes to Taffy. The root fills the viewport.
  To bound recursive layout on the guest stack, the tree may descend
  up to 24 levels below the root. See [Taffy's MIT license](LICENSE-TAFFY)
  and [dependency licenses](DEPENDENCY-LICENSES).
* `runtime.rs` supplies the allocator and panic handler on EwokOS.
* `counter.rs` and `ui.rs` are historical Rust examples compiled only
  with `#[cfg(test)]`. The guest application runs the JS bundle.

From this directory, run `cargo test --locked` for host tests. The upstream
microbenchmark is ignored by default. The first build needs access to
crates.io unless Cargo already has the locked dependencies cached.
