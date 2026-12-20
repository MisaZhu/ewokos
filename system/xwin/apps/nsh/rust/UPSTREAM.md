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
* `counter.rs` translates `examples/counter/App.tsx` into Rust, adding
  keyboard input and reset, and laying out five recent values horizontally.
* `ui.rs`, `runtime.rs` and `ffi.rs` implement the EwokOS layer. The
  View/Text builder uses relative boxes and redraws the whole window via
  synchronous C callbacks. One process owns one window. This subset does
  not include Taffy, the upstream element API, QuickJS or TSX loading.

For host tests, run `rustc --edition 2024 --test lib.rs -o /tmp/nsh-tests && /tmp/nsh-tests`
here. The upstream microbenchmark is ignored by default.
