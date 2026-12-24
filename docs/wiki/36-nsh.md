# 36 Native Shell (NSH) on EwokOS: Architecture, Widget++ Tailwind CSS and Application Development

> Language: **English** | [中文](36-nsh.zh.md)
>
> Goal: understand what the Native Shell (NSH) port brings to EwokOS, how its
> QuickJS/TypeScript, Rust layout/reactive graph, Widget++ native backend and
> EwokOS services fit together, and how Widget++ integrates Tailwind-style
> utility classes for both TSX and native C++ applications. You will build and
> verify the stack on QEMU/AArch64, then walk through two complete Gomoku
> implementations: a TSX/Canvas application running inside NSH, and a
> standalone C++ Widget++ application styled with Tailwind utilities.
>
> This chapter builds on [12 Writing Your Own Applications](12-apps.md),
> [13 Graphics and the Window System](13-graphics.md),
> [16 Library Ecosystem Overview](16-libs-overview.md),
> [18 Common Libraries](18-libs.md),
> [19 Extra Libraries](19-extra-libs.md) and
> [25 Runtime Dynamic Loading](25-dlopen.md). Terms are collected in the
> [Glossary](99-glossary.md).

Every code reference below points to a real file in this repository:

| Component | File |
|---|---|
| NSH host and build | [`system/xwin/apps/nsh/`](../../system/xwin/apps/nsh/), [`Makefile`](../../system/xwin/apps/nsh/Makefile) |
| NSH architecture, APIs, build and limits | [`system/xwin/apps/nsh/README.md`](../../system/xwin/apps/nsh/README.md) |
| QuickJS-ng SDK library | [`system/basic/libs/quickjs/`](../../system/basic/libs/quickjs/) |
| Checked-in TSX compiler | [`res/compiler.js`](../../system/xwin/apps/nsh/res/compiler.js), [`compiler/README.md`](../../system/xwin/apps/nsh/compiler/README.md) |
| Rust reactive graph, layout and WGSL host | [`rust/UPSTREAM.md`](../../system/xwin/apps/nsh/rust/UPSTREAM.md), [`rust/Cargo.toml`](../../system/xwin/apps/nsh/rust/Cargo.toml) |
| Widget++ Tailwind utilities | [`system/xwin/libs/widget++/README.md`](../../system/xwin/libs/widget++/README.md) |
| Widget++ style API | [`Style.h`](../../system/xwin/libs/widget++/include/Widget/Style.h), [`Selector.h`](../../system/xwin/libs/widget++/include/Widget/Selector.h) |
| Widget++ style smoke test | [`tests/style-smoke.cc`](../../system/xwin/libs/widget++/tests/style-smoke.cc) |
| TSX style/effects checks | [`widget-style.js`](../../system/xwin/apps/nsh/tests/widget-style.js), [`widget-effects.js`](../../system/xwin/apps/nsh/tests/widget-effects.js), [`Effects.tsx`](../../system/xwin/apps/nsh/tests/Effects.tsx) |
| NSH Gomoku (TSX/Canvas) | [`system/xwin/apps/gomoku/`](../../system/xwin/apps/gomoku/), [`README.md`](../../system/xwin/apps/gomoku/README.md) |
| NSH Gomoku sources | [`res/App.tsx`](../../system/xwin/apps/gomoku/res/App.tsx), [`res/Board.tsx`](../../system/xwin/apps/gomoku/res/Board.tsx), [`res/engine.ts`](../../system/xwin/apps/gomoku/res/engine.ts), [`launcher.c`](../../system/xwin/apps/gomoku/launcher.c) |
| Native Gomoku (Widget++/Tailwind) | [`system/xwin/apps/GomokuNative/`](../../system/xwin/apps/GomokuNative/), [`README.md`](../../system/xwin/apps/GomokuNative/README.md) |
| Native Gomoku sources | [`main.cc`](../../system/xwin/apps/GomokuNative/main.cc), [`Game.h`](../../system/xwin/apps/GomokuNative/Game.h), [`Game.cc`](../../system/xwin/apps/GomokuNative/Game.cc), [`tests/game.cc`](../../system/xwin/apps/GomokuNative/tests/game.cc) |
| QEMU Gomoku test | [`porting.qemu/test_gomoku.py`](../../porting.qemu/test_gomoku.py) |
| QEMU NSH tests | [`porting.qemu/test_nsh.py`](../../porting.qemu/test_nsh.py), [`porting.qemu/test_nsh_gallery.py`](../../porting.qemu/test_nsh_gallery.py) |
| Application build selection | [`system/xwin/apps/Makefile`](../../system/xwin/apps/Makefile) |

---

## 36.1 Why port NSH to EwokOS

EwokOS user space is a collection of static ELF programs linked against
`libewoksys`, `libx`, `libx++` and `libwidget++`. That model is small and
predictable: an application is compiled for AArch64 and runs directly on the
microkernel. Its cost is iteration speed. Every new screen, layout experiment
or visual tweak requires editing C++, rebuilding the application, and linking
it again.

**Native Shell (NSH)** adds an optional second application model. It runs raw
`.tsx`/`.ts` source files inside an ordinary EwokOS X window, compiles
TypeScript and JSX inside the guest, and renders the result through the same
xserverd/Widget++ stack as native applications.

What is actually in this port:

- **An upstream-derived NSH host.** The implementation follows
  [longbridge/nsh v0.10.1](https://github.com/longbridge/nsh/tree/b799cb02bf7b01ffec81b2d2df6b42fee56f9b74)
  and reuses the upstream TSX examples (Counter, Keyboard and the official
  Gallery) unchanged. The EwokOS host implements a subset of the
  upstream platform API.
- **QuickJS-ng 0.18.0, built as an SDK library.** The engine is the static
  `libquickjs.a` also used by other EwokOS runtimes; NSH runs its own
  single-threaded VM and ships the engine license with the application.
- **A checked-in TSX compiler.** Sucrase 3.35.0 is bundled into
  `res/compiler.js` and executed *inside* the guest. No Node.js, npm or
  browser is needed at runtime to open a TSX file, and the source is not
  pre-bundled by a host toolchain.
- **Upstream Rust building blocks.** The reactive graph comes from
  `nsh-core`; layout is Taffy 0.16.0; WGSL shader validation/interpretation
  uses Naga 30.0.2. They are compiled for `aarch64-unknown-none` as a `no_std`
  + `alloc` static library.
- **A Widget++ native backend.** TSX controls are mapped onto retained
  Widget++ controls and drawing commands per window, using Taffy rectangles
  for layout and hit testing. `renderer="nsh-xwin"` also enables Widget++'s
  Tailwind-style drawing, state variants and animation.
- **A shared styling language with native C++.** Widget++ parses
  Tailwind-style utility classes in C++ as well. A native `LabelButton` and
  an NSH `<Button>` can express the same design tokens and state variants
  without shipping a browser or a CSS engine.

### Porting value at a glance

| Value | What it means on EwokOS |
|---|---|
| **Faster application iteration** | Edit TSX/TS resources, deploy them with the existing `/apps/nsh` binary, close and reopen the app. No C++ recompilation or bundler step is needed for UI changes. |
| **Native integration, not a browser** | NSH uses xserverd windows, libx input and frame delivery, EwokOS fonts, graph drawing, Widget++ controls, and the same desktop shell as native apps. Controls live inside their window; adding a button does not create a separate xserverd window. |
| **One design system for TSX and C++** | Widget++ Tailwind utilities work in both `nsh-xwin` TSX and native C++ widgets: colors, spacing, radius, typography, gradients, shadows, state variants, responsive breakpoints and transitions. |
| **Platform capability testbed** | Building and running NSH exercises the libx frame path (using `IPC_IO_FRAME` when the kernel provides it, or the shared-memory legacy fallback on the unmodified kernel), QuickJS static linking, loopback sockets/WebSocket, PCM sound, FFmpeg video, EWebView, Naga WGSL interpretation, persistent storage generations, and multi-surface desktop windows. |
| **Opt-in and bounded** | `NSH=yes` is required and only AArch64 is supported. A normal X build remains free of the Rust toolchain. The host documents partial coverage and enforces stack, heap, input and execution budgets. |

> **Scope note.** This is a partial implementation, not a full upstream NSH
> distribution. The reactive core, module loader, timers, signals, computed
> values and a substantial set of controls and platform APIs are present, but
> the JIT, upstream CLI, OS notification service and general-purpose shell are
> not. Section 36.2.5 lists the boundaries explicitly.

---

## 36.2 Architecture and runtime model

### 36.2.1 The stack at a glance

```text
                     ┌──────────────────────────────────────────────┐
  application        │  App.tsx / *.tsx / *.ts (raw source files)   │
                     └──────────────────────┬───────────────────────┘
                                            │ Sucrase compiler.js
                                            │ TS + JSX + imports
                     ┌──────────────────────▼───────────────────────┐
  JavaScript         │ QuickJS-ng VM + runtime.js / base.js         │
                     │ signals · effects · mounts · timers · APIs   │
                     └───────┬───────────────┬──────────────┬───────┘
                             │               │              │
                 reactive graph          layout        platform calls
                 (Rust reactive.rs)     (Taffy)       (bridge.c)
                             │               │              │
                     ┌───────▼───────────────▼──────────────▼───────┐
  native host        │ main.c · bridge.c · widgets.cpp · desktop.c  │
                     │ standard.c · shader_cpu.cpp · sound.c        │
                     │ video.c · webview.c · process.c · settings.c │
                     └──────────────────────┬───────────────────────┘
                                            │ Widget++ / libx / graph
                     ┌──────────────────────▼───────────────────────┐
  EwokOS desktop     │ xserverd · libx · libgraph · fonts · input   │
                     │ frame present · netd/socket · wolfSSL · zlib │
                     │ FFmpeg (projects) · EWebView (projects)      │
                     └──────────────────────────────────────────────┘
```

The stack keeps responsibilities deliberately separated:

| Layer | Main artifacts | Responsibility |
|---|---|---|
| TSX source | `res/*.tsx`, `res/*.ts` | Application UI, state, game rules, drawing callbacks |
| Compiler | `res/compiler.js` | Strip TypeScript, transform JSX and CommonJS imports on the guest |
| JS runtime | `res/runtime.js`, `res/api.js`, `res/base.js`, `standard.js`, `plot.js`, `terminal.js`, `shader.js`, `media.js`, `desktop.js`, `webview.js` | Signals, computed/effects, component reconciliation, NSH APIs and standard modules |
| Native bridge | `bridge.c`, `widgets.cpp`, `desktop.c`, `standard.c` | Module/host bindings, layout orchestration, native controls, multiple surfaces, platform services |
| Rust library | `libnsh.a` from `rust/` | Reactive version graph, Taffy layout, Naga WGSL front end |
| Media/rendering helpers | `main.c`, `shader.c`, `shader_cpu.cpp`, `sound.c`, `video.c`, `webview.c` | Canvas borrowing, damage/clip/text/rect painting, CPU shaders, PCM mixing, FFmpeg playback, embedded web views |
| EwokOS desktop | `xserverd`, `libx`, `libx++`, `libgraph`, Widget++, fonts, input/IME, IPC | Windows, framebuffers, events, presentation and drawing primitives |

### 36.2.2 Compiling TSX inside the guest

The compiler is a self-contained JavaScript bundle in `res/compiler.js`. It is
produced on a development machine from Sucrase and checked in, so building or
running EwokOS never needs npm. Rebuilding the bundle follows
[`compiler/README.md`](../../system/xwin/apps/nsh/compiler/README.md); the
generated file carries the compiler licenses.

At launch, the host loads an entry file such as `/apps/gomoku/res/App.tsx`
and asks the QuickJS runtime to load and evaluate it. Relative imports resolve
below the entry directory. The loader tries `.tsx` and `.ts` extensions (or
uses an explicit extension) and caches each resolved module for the lifetime
of the process. This gives a familiar component style:

```tsx
import { Button, Canvas, Text, View, mount, signal, windowSize } from "nsh";
import { chooseMove, winningLine } from "./engine";

mount(() => <Window id="main" renderer="nsh-xwin"><App /></Window>);
```

There is no bundle step and no browser DOM. The component function is
evaluated by QuickJS; `mount` and the runtime reconcile returned JSX nodes
against the native tree. Because each resolved module is cached, editing a
file takes effect on the *next launch after deploying the new resource*, not
during an already-running process.

Two resource limits are important when designing an application:

- Normal TSX applications get a 1 MiB AArch64 stack with a 512 KiB QuickJS
  stack budget.
- The Gallery uses a dedicated 4 MiB stack, a 2 MiB QuickJS stack budget and
  a 64 MiB JS heap limit.
- QuickJS also polls an interrupt budget, and the host bounds scripts and
  promise chains independently of the guest clock.

Only trusted source should be executed. The interpreter has resource limits,
but it does not implement upstream NSH's signed package and capability system.

### 36.2.3 Reactivity, layout and the frame pipeline

NSH does not draw a virtual DOM in JavaScript. Signals live in JavaScript,
while the Rust reactive graph tracks their versions and invalidation:

1. An event arrives from libx (mouse, keyboard, timer, or an internal frame
   request).
2. The host dispatches it to the QuickJS callback. A handler updates a signal,
   for example `moves.set(next)`.
3. The reactive graph records which component boundaries read that signal and
   requests a repaint for the affected surface.
4. During render, the runtime re-evaluates the dirty components, produces
   native control descriptions and runs Canvas callbacks where needed.
5. Rust Taffy computes layout from flexbox/grid/block styles and intrinsic
   text sizes. The bridge maps the resulting absolute rectangles into the
   native Widget++ tree.
6. Widget++ updates its retained controls in place where possible, paints
   changed rows or regions, and reports damage. `xserverd` receives the damage
   and presents the frame.

The expensive work is skipped where possible. The host advertises
`nativeXwinSparse === 1`: only changed and touched rows cross the JS boundary,
stable controls update in place, and structural changes rebind retained rows.
`nativeXwinStats()` reports counts such as `sparseFrames`, `sparseRows`,
`patchFrames` and live control types for the current window. Paint records
survive while geometry, text lines, clipping and transforms remain stable;
`cachePaint={false}` opts a subtree out.

The display path is equally deliberate:

- libx handles shared window buffers and presentation through `/dev/x`.
  The default desktop uses asynchronous delivery.
- On kernels that provide the IPC transport, libx can negotiate
  `IPC_IO_FRAME` and wait for `PX_PRESENT`. This `origin-kernel` branch keeps
  the upstream kernel unchanged, so that transport is absent: the compatibility
  layer reports legacy mode, `IPC_IO_FRAME=0`, and libx uses the shared-memory
  fallback. The default test observes `present=async`; with `fps_async`
  disabled, `test_nsh.py --sync` observes blocking `present=legacy`.
- The canvas is borrowed only while painting. Damage rectangles and clip
  state are staged per window; clean frames can skip painting entirely.

A concrete trace for the Gomoku app is:

```text
click on board
  → libx mouse event
  → widgets.cpp delivers the Canvas press
  → App.tsx play() computes an intersection with Board.tsx
  → moves.set(next) / hint.set(-1)
  → signal version changes → component invalidation
  → Taffy recomputes layout, Canvas drawRects builds the board paint
  → Widget++ paints retained controls + Canvas commands
  → damage region → xserverd → framebuffer
```

### 36.2.4 Host components and native backends

The C/C++ host is split by responsibility:

| File | Role |
|---|---|
| [`main.c`](../../system/xwin/apps/nsh/main.c) | Opens the main window, owns the borrowed canvas, clipping, text/icons/video blits, damage staging, input dispatch, smoke/gallery entry points and frame hashing. |
| [`bridge.c`](../../system/xwin/apps/nsh/bridge.c) | Creates the QuickJS runtime/context, registers native functions and modules, handles timers, module loading, interrupt budgets, render dispatch and error/test status. |
| [`widgets.cpp`](../../system/xwin/apps/nsh/widgets.cpp) | Widget++ backend: maps TSX controls to native `View`, `Label`, `Button`, `EditLine`, `List`, `Scroll`, `Canvas`, `SwitchButton`, `Checkbox`, `Slider`, `Grid`, `Tree`, `Menu`, `Text`, surfaces and live engines. Exposes `nativeXwin*` functions and the sparse/batch protocol. |
| [`desktop.c`](../../system/xwin/apps/nsh/desktop.c) | Up to 12 xserverd surfaces per process, window lifecycle, bounds/maximize/focus/state, tray menus, notifications and global shortcuts. |
| [`standard.c`](../../system/xwin/apps/nsh/standard.c) | QuickJS Standard APIs: Buffer/path/URL/Punycode support, wolfSSL digests/HMAC, CRC32/CRC32C, WebCrypto digest, gzip/deflate/raw deflate, process events, files under `/tmp/nsh`, loopback TCP/WebSocket and subprocess helpers. |
| [`shader.c`](../../system/xwin/apps/nsh/shader.c), [`shader_cpu.cpp`](../../system/xwin/apps/nsh/shader_cpu.cpp) | Naga 30 WGSL parsing/validation in the guest, CPU interpretation of the validated IR, and precompiled C++ fast paths for the bundled shaders. |
| [`sound.c`](../../system/xwin/apps/nsh/sound.c) | Decodes short 16-bit PCM WAV cues and mixes up to 16 voices on the libx event loop. |
| [`video.c`](../../system/xwin/apps/nsh/video.c) | Local FFmpeg H.264/AAC playback through the projects FFmpeg port. |
| [`webview.c`](../../system/xwin/apps/nsh/webview.c) | Embeds EWebView (Gumbo/litehtml and a separate Mario JS VM for inline content). |
| [`process.c`](../../system/xwin/apps/nsh/process.c), [`settings.c`](../../system/xwin/apps/nsh/settings.c) | System/process information and settings/application-launch helpers used by bundled apps. |

The Widget++ mapping is intentionally close to upstream NSH's control model:

| TSX content | Widget++ implementation |
|---|---|
| `View`, `Text`, `Button` | Fixed containers, styled `Blank`, `Label` and `Button` |
| `Input`, `TextView` | `EditLine` for single-line editing, `Text` and styled children for documents |
| `Switch`, `Checkbox`, `Toggle`, `Radio` | `SwitchButton` with state supplied by the TSX owner |
| `Slider` | `Slider` with pointer capture and a normalized position |
| `List`, `ScrollView`, `DataTable` | `List`, `Scrollable` and `Grid` with Taffy-sized rows and cells |
| `Tree` | `Tree` containing tree-node models and clickable rows |
| `Menu` | inline `List` with menu-item models and button selection |
| `Canvas`, `Image`, `Plot`, `Shader`, `WebView`, `Video` | styled drawing surfaces backed by the existing engines |

Complex controls remain controlled components: JavaScript owns values,
callbacks and composition; the native host keeps a separate retained tree per
window and reuses compatible controls in sibling order. `nativeXwinStats()`
exposes the live control counts and paint/event counters for debugging.

Desktop integration supports:

- multiple windows (up to 12 surfaces per process), including popup/tray-style
  windows;
- a tray icon window with a popup menu;
- fullscreen via window maximization;
- global shortcuts of the form Ctrl+Alt plus one letter;
- guest-local, session-scoped notifications with an explicit consent window;
- storage under the guest user's `~/.nsh`, alternating two generations so a
  truncated write does not destroy the previous readable generation.

Other gallery backends worth knowing:

- **Shader**: Naga parses new WGSL fragments in the guest and interprets the
  validated IR on the CPU. Scalar/vector math, uniforms, functions, branches,
  loops, switch, matrix products, fixed arrays and texture sampling are
  supported; derivatives and some built-ins are not. Local arrays hold up to
  16 scalar components and uniform arrays up to 256 `vec4f` values.
- **WebView**: embeds EWebView with Gumbo, litehtml and a separate Mario JS VM
  for inline content. Live HTTP requests need a networked guest and the
  explicit `network={true}` prop; scripts are disabled on URL pages.
- **Video**: plays local H.264 and AAC media using the projects FFmpeg port.
- **Sound**: loads WAV cues from resources or bytes and mixes PCM voices.
- **Standard APIs**: loopback TCP/WebSocket clients can connect to eight
  distinct guest ports in 1024–65535; WebSocket payloads are single frames up
  to 65535 bytes; subprocesses support `echo` and `cat` with at most 256 bytes
  of input; hash/compression input and decompressed output are capped at 1 MiB.

### 36.2.5 Capabilities and explicit limits

**Works today**

- Raw TSX/TS evaluation in the guest with relative module resolution and
  caching.
- Reactive signals, computed values, effects, conditional JSX, timers,
  component functions, `untracked`, `batch`, cleanup and mount.
- A broad control set: views, text, buttons, inputs, lists, scroll views,
  data tables, trees, menus, sliders, switches, Canvas/Image/Plot/Shader,
  WebView and Video surfaces.
- Widget++ Tailwind-style classes, state variants, responsive breakpoints,
  combinators/selectors, gradients, shadows, animations and transitions.
- Multi-window desktop, tray, notifications, shortcuts, storage generations,
  sound, video, shader and WebView backends, plus the Standard APIs listed
  above.
- Opt-in build and a QEMU verification suite covering smoke, async and blocking legacy present,
  module loading, editing TSX, gallery, keyboard, controls, sparse updates,
  loopback, video, WGSL, sound, desktop, storage and utility APIs.

**Known limits**

- This is a partial implementation aligned with upstream NSH v0.10.1. It does
  **not** provide the upstream JIT, CLI, OS notification service or a
  general-purpose shell for Terminal. Editor and RichEditor implement only a
  subset of upstream editing commands.
- Nested text is flattened. Only a subset of Flexbox styles and Canvas
  operations is supported. Motion uses reduced-motion behavior.
- A visible Gallery entry does not imply that every upstream backend is
  implemented.
- Only trusted source should be run; signed packages and capabilities are not
  implemented.
- Brotli and Zstandard are unavailable. Secure random methods report
  `ERR_FEATURE_UNAVAILABLE_ON_PLATFORM`; `crypto.randomUUID` keeps a legacy
  session identifier for Gallery compatibility, and session UUIDs must not be
  used as secrets.
- The guest data directory is volatile. `standard.c` restricts file operations
  to `/tmp/nsh`.
- The host exposes `nativeXwin*` extensions and is intentionally shaped to
  EwokOS's single-threaded libx event loop; it is not a general WebAssembly or
  browser environment.
- `origin-kernel` does not modify the kernel: the kernel-side IPC mailbox and
  POSIX transport are not present, so keyed `IPC_IO_FRAME` presentation and the
  kernel IPC audit are unavailable. `libewoksys` supplies legacy compatibility
  stubs (legacy router mode, no-op POSIX present signalling, legacy device
  route hooks and DMA buffer helpers) and the frame pipeline uses shared-memory
  presentation instead.

---

## 36.3 Building, running and verifying NSH

### 36.3.1 Prerequisites

Prepare the EwokOS AArch64 tools on `PATH` (`aarch64-none-elf-*`), Python 3,
Cargo and Rust. The tested environment uses GCC 14.2.1, Rust 1.96.0 and 16 KiB
guest pages. NSH is opt-in and requires `ARCH=aarch64`; a normal X build does
not need Rust.

```sh
git submodule update --init projects
git -C projects submodule update --init --recursive browser/libs/ewebview
rustup target add aarch64-unknown-none
make -C porting.qemu/kernel QEMU_MEM=1024
make -C porting.qemu/system x NSH=yes -j1
```

The X build produces `apps/nsh/nsh`, `apps/gomoku/gomoku` and the other NSH
applications under `porting.qemu/system/build_aarch64/rootfs`. The build needs
the nested EWebView module and FFmpeg from `projects`. `taffy.mk` builds the
Rust static library; `webview.mk` adds the embedded browser objects and
resources. The compiler is checked in, so only rebuilding `compiler.js` needs
Node and npm. Use a clean build when changing kernel memory size or upgrading
xserverd, and use `-j1` for a fresh SDK build because parallel installs can
compete over generated headers.

### 36.3.2 Running in the guest

Inside the EwokOS X session:

```sh
/apps/nsh/nsh
/apps/nsh/nsh /apps/nsh/res/Keyboard.tsx
/apps/nsh/nsh /apps/nsh/res/gallery/App.tsx
/apps/nsh/nsh --gallery
/apps/nsh/nsh --gallery Accordion
/apps/nsh/nsh /home/misa/App.tsx
```

The default entry is the Counter example: its red and green buttons change the
count and show recent values. The Keyboard example logs key transitions (try
Tab and Space; close it with the title bar because it captures Escape). The
last command loads a user TSX file from the guest filesystem; changes take
effect on the next launch.

Gallery is loaded from the unmodified upstream TSX files in
`res/gallery/` and `res/nsh-gallery-ui/`. The optional demo name overrides
`NSH_GALLERY_DEMO`, which defaults to `Switch`. The first Gallery selection
can briefly show Stocks while asynchronous lazy imports resolve; allow extra
time under TCG.

### 36.3.3 Verification commands

From the repository root:

```sh
# Rust host tests for the reactive graph and layout glue
make -C system/xwin/apps/nsh ARCH=aarch64 HW=virt test-rust

# Interactive QEMU smoke test (default async present)
python3 porting.qemu/test_nsh.py

# Blocking legacy presentation (fps_async disabled)
python3 porting.qemu/test_nsh.py --sync

# Runtime TSX edit and module-resolution checks
python3 porting.qemu/test_nsh.py --edit-tsx
python3 porting.qemu/test_nsh.py --modules

# Gallery, controls, keyboard and specialized backends
python3 porting.qemu/test_nsh_gallery.py --output /tmp/ewok-gallery
python3 porting.qemu/test_nsh_gallery_controls.py --output /tmp/ewok-controls
python3 porting.qemu/test_nsh_loopback.py --output /tmp/ewok-loopback
python3 porting.qemu/test_nsh_video.py --output /tmp/ewok-video
python3 porting.qemu/test_nsh_wgsl.py --output /tmp/ewok-wgsl
python3 porting.qemu/test_nsh_sound.py --output /tmp/ewok-sound
```

`test_nsh.py` runs `/apps/nsh/nsh --smoke` and the upstream `App.test.tsx`,
presses +1, +1 and −1 through libx, and checks the count, pixel hashes,
frame capability and presentation mode. On the unmodified `origin-kernel` the
serial markers are `IPC_IO_FRAME=0`, `present=async` (default) or
`present=legacy` (`--sync`) and `NSH_SMOKE_OK`. `--edit-tsx` boots a second disposable copy with the initial
count changed to 40 and expects 41, proving that the same binary executes new
TSX resources. `--modules` splits the example into three files to exercise
relative imports, duplicate imports and cycles.

On Apple Silicon, add `--hvf` to the QEMU tests that support accel override,
and use `--jobs 4` for parallel guests when running the all-pages gallery
matrix. All tests use disposable copies of the root filesystem and do not
require networking (the loopback test uses a guest-only echo server).

---

## 36.4 Widget++ and Tailwind CSS

This is the most reusable part of the port for *both* programming models.
Widget++ implements a Tailwind-style utility-class resolver in C++ and draws
through EwokOS's graph layer. It does not need QuickJS or a browser for native
applications, and `nsh-xwin` uses the same resolver for TSX.

### 36.4.1 Design goals

- **Native C++ apps get utility styling without a CSS engine.** A native
  `Widget` can be given a class string; built-in controls (`RootWidget`,
  `Blank`, `Label`, `Button`, `LabelButton`) render it directly, and custom
  widgets can opt in by calling `paintStyle()` and/or reading
  `computedStyle()`.
- **A style is a value, not a separate stylesheet process.** Layout, colors,
  borders, radius, typography, gradients, shadows, transforms, animations and
  transitions are resolved into a compact `Style` value and painted by
  Widget++.
- **TSX and native share the vocabulary.** The same utility tokens
  (`bg-accent`, `text-on-accent`, `rounded-xl`, `hover:bg-blue-600`,
  `md:grid-cols-4`, `shadow-lg`, `animate-spin`, …) work in both paths.
- **Legacy controls keep working.** A widget with no class set follows the
  original Widget++ drawing path. `setClass(nullptr)` removes styling.

### 36.4.2 Two consumption paths

#### Native C++ path

```cpp
#include <Widget/RootWidget.h>
#include <Widget/LabelButton.h>

Ewok::RootWidget* root = /* your root widget */;
root->setClass("flex-row items-center gap-3 p-4 bg-surface");

auto* button = new Ewok::LabelButton("Save");
button->setClass(
    "w-32 h-11 rounded-xl bg-accent text-on-accent "
    "hover:bg-blue-600 active:bg-blue-700 disabled:opacity-50 "
    "transition-colors duration-150");
root->add(button);
```

- `Widget::setClass(const char* classes)` binds a utility string. The string
  is cached by content, state, breakpoint and palette; unknown classes are
  skipped.
- `Widget::computedStyle()` returns the resolved `Style*`, or `nullptr` when
  no class/program is bound.
- `Widget::setStyle(const StyleProgram&)` takes a precompiled style program
  (see `stylec` below). The program must outlive the widget.
- `RootWidget::setStyleTheme(true)` selects dark mode. For a custom palette,
  start from `StyleTheme::defaults(true)`, modify its ARGB fields
  (`surface`, `primary`, `secondary`, `accent`, `onAccent`, `line`) and pass
  it to `setStyleTheme(true, &palette)`.
- Background transitions need repaint ticks; call `WidgetWin::setTimer(60)`
  (or the timer rate your application needs).
- `RootWidget::setStyleSheet(const StyleSheet&)` attaches selector rules.
  The rules and strings are borrowed and must remain alive while bound;
  `setStyleSheet({})` clears them.

Custom native widgets participate by calling the protected `paintStyle()` in
`onRepaint` before drawing their own content:

```cpp
class Badge : public Ewok::Widget {
    void onRepaint(graph_t* g, XTheme* theme, const grect_t& a) override {
        paintStyle(g, theme, a);  // draws the Tailwind background/border/radius
        /* draw custom content on top */
    }
public:
    Badge() { setClass("rounded-lg bg-[#193f36]"); }
};
```

If a custom widget reads values instead of using the built-in painter, it
uses `computedStyle()` after `paintStyle()` or at any point after the style
has been resolved.

#### TSX `nsh-xwin` path

Set `renderer="nsh-xwin"` on the outermost `Window` imported from
`nsh/desktop`:

```tsx
import { View, Text, mount } from "nsh";
import { Window } from "nsh/desktop";

const sheet = {
  "#examples > View.tile:first-child": "bg-radial from-white to-blue-600",
  "#control > .caption": "text-white text-lg font-bold",
};

mount(() => (
  <Window renderer="nsh-xwin">
    <View class="flex-1 bg-slate-100" styleSheet={sheet}>
      <Text
        class="text-sm text-primary dark:text-white"
        style={{ fontSize: 16 }}
      >
        EwokOS
      </Text>
    </View>
  </Window>
));
```

- Use `class` or `className`; when both are present, `class` wins. Explicit
  `style` properties override class properties (in the example, the final font
  size is 16).
- Layout uses Taffy. The native resolver supplies state variants, palette
  colors and responsive rules *before* Taffy measures the tree.
- `styleSheet` is scoped to the current `View` and descendants. IDs come from
  `id` or `testID`.
- Dark mode comes from the NSH color scheme.
- `renderer="nsh-xwin"` enables Widget++ drawing and animation for the window.
  Other applications without this option keep the default renderer. Both paths
  share QuickJS signals, Taffy layout and the XWin event loop.
- TSX owns scheduling and color-transition intermediate values; the native
  painter handles gradients, shadows and dynamic boxes.

### 36.4.3 Supported utilities

| Category | Examples | Constraints |
|---|---|---|
| Size and spacing | `w-full h-10 min-w-12 p-2.5 px-[11px] gap-3` | Numeric spacing base is 4; bracketed values are pixels. Negative values mean unset except dimensions, where `-2` means 100%. |
| Flex layout | `flex-row flex-col flex-1 items-center justify-between` | Native `Container` preserves FIXED positioning for manually placed children. |
| Grid | `grid grid-cols-2 md:grid-cols-4` | 1–32 columns. Native allocates equal-width/equal-height cells; TSX uses Taffy equal columns. |
| Colors | `bg-blue-500 text-white border-line bg-[#007aff] bg-black/50` | Theme roles include `surface`, `primary`, `secondary`, `accent`, `on-accent` and `line`. |
| Drawing | `text-sm font-semibold text-center border rounded-lg bg-gradient-to-r from-indigo-500 via-blue-500 to-sky-500` | Built-in painter covers `RootWidget`, `Blank`, `Label`, `Button` and `LabelButton`. |
| State variants | `hover:`, `active:`, `focus:`, `disabled:`, `dark:` | Combinable, e.g. `dark:hover:bg-blue-700`. |
| Breakpoints | `sm`, `md`, `lg`, `xl`, `2xl` | Window widths 640, 768, 1024, 1280 and 1536 pixels. |

Precedence rules are deterministic:

1. More state conditions win (for example `dark:hover:` over `hover:`).
2. Equal state conditions fall back to state-bit priority, then breakpoint,
   then declaration order.
3. Results are cached by class content, state, breakpoint and palette;
   unknown classes are skipped at runtime.

Gradients, shadows, animation and transforms are also utility-driven:

- **Gradients**: `bg-radial from-white to-blue-600 to-70%` radiates from the
  center; `bg-conic from-red-500 via-green-500 to-blue-500` interpolates
  clockwise from the top. One optional middle stop is supported.
- **Shadows**: `shadow-lg shadow-black/20`, `inset-shadow-sm`, or arbitrary
  syntax such as `shadow-[0_6px_20px_rgba(16,20,30,0.08)]`. A single outer or
  inner shadow is painted; outer shadows are clipped by ancestor clipping.
- **Animations**: `animate-spin`, `animate-ping`, `animate-pulse`,
  `animate-bounce`; `animate-none` disables animation.
- **Transitions and transforms**: `transition-colors duration-300`
  interpolates background, text and border colors on state changes;
  `rotate-12 skew-x-6 scale-90` transform the widget box.

Important native constraints:

- Native animations depend on the window timer (`WidgetWin::setTimer`).
- Transforms apply to the control box, not to a whole subtree or glyph texture
  as one rotated image. Hit testing still uses the layout rectangle.
- Overflowing animations or shadow changes may trigger a full-window repaint.
- Custom CSS keyframes are not parsed.
- `stylec` rejects unsupported classes at build time, while the runtime
  resolver skips unknown classes.

### 36.4.4 Combinators and `StyleSheet`

Native applications bind a `StyleSheet` through
`RootWidget::setStyleSheet`; TSX passes a `styleSheet` object to a `View`.
The selector matcher implements type, ID, class, attribute, descendant,
child, adjacent/general sibling, structural, state, `:is()`, `:where()` and
`:not()` selectors. Matching rules merge by specificity and definition order,
then the element's own class list is appended.

| Purpose | Selector examples |
|---|---|
| Combinators, descendants, children | `#settings .panel > LabelButton.action` |
| Adjacent and following siblings | `#save + Label`, `.peer:disabled ~ .caption` |
| Attributes | `[name="save"]`, `[class~="item"]`, `[id^="row-"]` |
| Structure and state | `.item:nth-child(2n+1)`, `:last-child`, `:checked`, `:focus` |
| Lists and filters | `:is(.primary,.secondary):not(:disabled)`, `:where(#tools) > *` |

Additional variants include `first:`, `last:`, `odd:`, `even:`,
`group-hover:`, `group-active:`, `peer-checked:` and related group/peer state
variants. Safety bounds keep matching predictable on a small guest: at most
128 merged rules per scope, 2048 bytes per selector, and limits on recursion
and backtracking. This is a selector-to-utility mapper, not a browser CSS
engine; it does not load `.css` files.

### 36.4.5 How Widget++ implements it

The public contract lives in [`Style.h`](../../system/xwin/libs/widget++/include/Widget/Style.h)
and [`Selector.h`](../../system/xwin/libs/widget++/include/Widget/Selector.h):

- `Style` is the resolved value: colors (`background`, `color`,
  `borderColor`), geometry (`width`, `height`, padding, margin, gap, flex,
  grid columns, font size, radius, border width, opacity, shadow, absolute
  offsets), gradient stops/direction, animation kind, transform fields, and
  the suggested shadow extent.
- `StyleProgram` is an array of `StyleOp` entries produced by the host
  `stylec` compiler. `Style::resolve(program, state, viewport, theme)`
  evaluates it at the requested state and breakpoint.
- `Style::resolve(const char* classes, state, viewport, theme)` parses and
  resolves utility strings at runtime and caches results.
- `Style::sample(elapsedMs, width, height)` produces an animation frame, and
  `Style::mix(from, to, elapsed, duration)` interpolates colors.
- `StyleSheet::collect()` appends applicable rules in cascade order, and
  `Style::resolve()` produces the final value.
- `styleBox()` and `styleGradient()` paint the resolved box/gradient through
  the graph layer. On platforms with the appropriate GPU backend a blob-backed
  fast path can be used; otherwise the CPU path paints the same result, and
  `widget_gpu_stats()` exposes seven diagnostic counters.

Widget++ style strings are runtime-cached and deliberately lightweight. The
resolver is also exposed as a host-only tool:

```sh
make -C system/xwin/libs/widget++ ARCH=aarch64 HW=virt test-style
system/xwin/libs/widget++/aarch64/stylec PrimaryAction \
  'bg-accent hover:bg-blue-600 text-white rounded-xl px-4' > PrimaryAction.h
```

Then in an application:

```cpp
#include "PrimaryAction.h"
button->setStyle(PrimaryAction);
```

`stylec` validates the class list, preserves state and breakpoint logic, and
emits a `StyleProgram`; it exits with an error for unsupported classes or
invalid identifiers. Regenerate headers whenever the style engine version
changes, and keep the generated program alive for as long as the widget uses
it. Precompilation is optional; both Gomoku implementations below use the
runtime `setClass` path so their styles can reflect responsive sizes and
game state.

### 36.4.6 Tests and examples

- `node system/xwin/apps/nsh/tests/widget-style.js` replays a mounted TSX
  window against a mocked native style boundary and checks class/state/dark/
  breakpoint forwarding, layout, paint slots and updates.
- `node system/xwin/apps/nsh/tests/widget-effects.js` exercises the real
  matcher/animation bridge: scoped selectors, sibling variants, gradients,
  shadows, animation frames and color interpolation.
- [`Effects.tsx`](../../system/xwin/apps/nsh/tests/Effects.tsx) is the visual
  example combining radial and conic gradients, all four animations, a shadow
  and a button color transition.
- `system/xwin/libs/widget++/tests/style-smoke.cc` runs in the guest and
  exercises layout, hover/active/focus/disabled states, dark theme, gradients,
  grid/breakpoint layout, selectors, transitions, animations and shadows. It
  prints `WIDGET_STYLE_OK` on success.
- The QEMU effects test (`system/xwin/apps/nsh/tests/effects_qemu.py`)
  installs the example into a disposable guest image, clicks the button, and
  samples framebuffer frames for movement, opacity, color interpolation and
  shadow falloff.

Build the style smoke test for the guest as follows:

```sh
make -C system/xwin/libs/widget++ ARCH=aarch64 HW=virt
make -C system/xwin/libs/widget++/tests ARCH=aarch64 HW=virt
# Run the resulting style-smoke binary inside the guest and expect:
# WIDGET_STYLE_OK
```

Because Widget++'s object layout changed to support styles, recompile *every*
native C++ application that links Widget++ with the same headers and static
library. Unstyled applications continue to use their legacy drawing paths,
but they still need a rebuild after upgrading the library.

---

## 36.5 Tutorial 1: Building an NSH Gomoku application

This tutorial follows [`system/xwin/apps/gomoku`](../../system/xwin/apps/gomoku/),
the green-icon Gomoku application written in TSX/TypeScript and running inside
NSH. It is a complete example of:

- loading and composing TSX without a bundler;
- reactive signals and timers for game state;
- custom pixel drawing with `Canvas` and `drawRects`;
- native controls and Widget++ Tailwind classes under `nsh-xwin`;
- responsive layout using `windowSize()` and explicit absolute positioning;
- host-side unit testing and QEMU framebuffer interaction testing.

### 36.5.1 What the app does

Open **Gomoku** in Applications or run `/apps/gomoku/gomoku` in xterm. The
default difficulty is Medium and the human plays Black first. Click a grid
intersection to place a stone.

- 15×15 freestyle rules: five or more in a row horizontally, vertically or
  diagonally wins; there are no forbidden moves.
- Easy picks randomly among the top-scoring candidates; Medium chooses by
  attack/defense score; Hard also predicts opponent replies and double
  threats. All three block immediate wins and take immediate wins when
  available.
- Hint marks a green suggested intersection. A red dot marks the latest move;
  winning stones are highlighted.
- Undo returns to before your previous move and also works while the AI is
  thinking. Choosing White lets the computer open. Changing sides or starting
  a new game mid-match requires Restart confirmation.

### 36.5.2 Files, launch path and build

| File | Purpose |
|---|---|
| [`res/engine.ts`](../../system/xwin/apps/gomoku/res/engine.ts) | Pure rules and AI: `winningLine()`, `evaluate()`, `chooseMove()` |
| [`res/Board.tsx`](../../system/xwin/apps/gomoku/res/Board.tsx) | Geometry mapping `intersection()`, stone/board painting and `boardPaint()` |
| [`res/App.tsx`](../../system/xwin/apps/gomoku/res/App.tsx) | Signals, game actions, responsive layout, controls and `mount()` |
| [`launcher.c`](../../system/xwin/apps/gomoku/launcher.c) | Tiny native launcher that retains the app identity and execs NSH |
| [`Makefile`](../../system/xwin/apps/gomoku/Makefile) | Installs the launcher and copies TSX/TS/icon resources |
| [`tests/engine.js`](../../system/xwin/apps/gomoku/tests/engine.js), [`tests/game.js`](../../system/xwin/apps/gomoku/tests/game.js) | Host-side logic and interaction tests |
| [`README.md`](../../system/xwin/apps/gomoku/README.md) | User-facing controls and build notes |

The launcher is intentionally minimal:

```c
#include <ewoksys/proc.h>
#include <stdio.h>

int main(void) {
    /* Retain the Gomoku identity for the Dock and xserverd. */
    proc_exec_with_cmdline("/apps/nsh/nsh",
        "/apps/gomoku/gomoku /apps/gomoku/res/App.tsx");
    fprintf(stderr, "gomoku: cannot start Native Shell\n");
    return 1;
}
```

`proc_exec_with_cmdline` replaces the process image with `/apps/nsh/nsh`
while keeping the command line visible to the desktop, so the Dock and
xserverd continue to identify the window as Gomoku rather than as a generic
NSH instance. The app depends on the matching `/apps/nsh` build.

Build everything (AArch64 virt):

```sh
rustup target add aarch64-unknown-none
git submodule update --init projects
git -C projects submodule update --init --recursive browser/libs/ewebview
make -C porting.qemu/kernel QEMU_MEM=1024
make -C porting.qemu/system x NSH=yes -j1
```

The Gomoku Makefile installs:

```sh
# conceptual layout under porting.qemu/system/build_aarch64/rootfs/apps/gomoku
gomoku
res/App.tsx
res/Board.tsx
res/engine.ts
res/icon.png
```

Run the app in the guest with `/apps/gomoku/gomoku` (or through Applications).
Updates are just resource updates: copy new `res/*.tsx`/`res/*.ts` files,
close the app, and open it again.

### 36.5.3 Step 1: rules and AI in `engine.ts`

The model is a flat array of 225 cells in row-major order: `0` empty, `1`
black, `2` white. This makes the rules independent of UI and trivial to test
in Node or inside the guest.

```ts
// Freestyle Gomoku. Each position is a row-major index, 0 empty, 1 black, 2 white.
const size = 15
const directions = [[1, 0], [0, 1], [1, 1], [-1, 1]]

export function winningLine(board: number[], index: number): number[] {
  const stone = board[index]
  if (!stone) return []
  for (const [dx, dy] of directions) {
    let x = index % size
    let y = Math.floor(index / size)
    const step = dy * size + dx
    while (inside(x - dx, y - dy) && board[y * size + x - step] === stone) {
      x -= dx
      y -= dy
    }
    const line = []
    while (inside(x, y) && board[y * size + x] === stone) {
      line.push(y * size + x)
      x += dx
      y += dy
    }
    if (line.length >= 5) return line
  }
  return []
}
```

`winningLine` walks to the start of the run in both directions and returns
every cell in a run of at least five. Returning all cells lets the UI
highlight an overline win (for example six stones in a row), not just the last
five.

The AI evaluates every empty point using windows of five cells. Each
five-cell window is indexed once at module initialization, so evaluating a
point only visits the windows that pass through it. A window containing both
colors is ignored; otherwise a point accumulates:

- `attack`: score for `side`'s stones in the window;
- `defense`: score for the opponent's stones in the window;
- `forced`: when three own stones leave exactly one missing point, another
  distinct missing point makes `forced === -2`, marking a double threat.

The weights are deliberately small and integer-based for speed:

```ts
const win = 1000000
const weights = [0, 2, 40, 1200, win]

function evaluate(board: number[], point: number, side: number) {
  let attack = 0
  let defense = 0
  let forced = -1
  const lines = windows[point]
  for (let j = 0; j < lines.length; j++) {
    const line = lines[j]
    let own = 0
    let other = 0
    let gap = -1
    for (let k = 0; k < 5; k++) {
      const p = line[k]
      if (board[p] === side) own++
      else if (board[p]) other++
      else if (p !== point) gap = p
    }
    if (!other) {
      attack += weights[own]
      // Two distinct winning replies cannot both be blocked.
      if (own === 3 && forced !== gap)
        forced = forced === -1 ? gap : -2
    }
    if (!own) defense += weights[other]
  }
  return { point, attack, defense, forced, score: attack + defense * 0.9 }
}
```

`chooseMove(board, side, level)` then applies a short candidate search:

1. Scan all empty points. If any move scores at least `win` on attack, return
   it immediately. Record an immediate opponent win as a required block.
2. If there is a block, play it. If the board is empty (or no point scores),
   prefer the center (`112`) or the first empty point.
3. Sort candidates by `attack + 0.9 * defense`.
   - **Easy (0)** picks randomly among up to the top 8 candidates.
   - **Medium (1)** picks the top candidate.
   - **Hard (2)** first returns a candidate with a forced double threat
     (`forced === -2`). Otherwise it tries the top 10 candidates, places each
     on a scratch copy, and measures the opponent's best reply. A reply with a
     double threat is penalized by 50000; the final score is
     `move.score - counter`.
4. Return the best point (or `-1` when no legal point exists).

This is not a full game-tree search: it is a fast tactical evaluator with a
one-ply reply check at Hard. It is strong enough for a responsive desktop game
and runs comfortably inside QuickJS. Because `engine.ts` has no NSH imports,
the host tests can compile it with the checked-in Sucrase compiler and run it
under Node.

### 36.5.4 Step 2: mapping clicks and painting the board

`Board.tsx` contains all geometry and pixel drawing. The board is drawn with
an immediate-mode callback of type:

```ts
type Rect = (x: number, y: number, w: number, h: number, r: number, color: number) => void;
type Press = { x: number; y: number; width: number };
```

The helper `intersection(event)` maps a press on the Canvas back to a board
index:

```ts
const round = Math.round;
export function intersection(event?: Press) {
  if (!event) return -1;
  const pitch = event.width / 16;
  const col = round(event.x / pitch) - 1;
  const row = round(event.y / pitch) - 1;
  return col < 0 || col >= 15 || row < 0 || row >= 15 ? -1 : row * 15 + col;
}
```

The grid has 15 lines placed at `(i + 1) * width / 16` for `i = 0..14`. The
first and last lines are inset by one pitch from the canvas edge, so a press
is snapped to the nearest intersection and rejected outside the grid. The
same mapping is used by the QEMU test when it computes click coordinates.

`boardPaint(board, last, hint, win)` returns the callback passed to Canvas
`drawRects`:

```tsx
<Canvas
  accessibilityLabel="Board"
  style={box(0, wide ? 0 : 60, size, size)}
  onPress={play}
  drawRects={boardPaint(board, last, hint(), line)}
/>
```

The callback draws, in order:

1. rounded wooden outer/inner frames and grain lines;
2. 15 horizontal and vertical grid lines with darker border lines and edge
   ticks;
3. five star points at indices `[48, 56, 112, 168, 176]`;
4. the hint marker at its intersection (three concentric disks);
5. every stone: a shadow offset down-right, optional winning highlight, the
   layered stone shading from `stone()`, and the latest/winning marker dot.

`stone()` is exported so the same drawing logic can render the logo and the
turn indicator on small Canvas surfaces. Colors are ARGB numbers such as
`0xff101714` for black and `0xffbda989` for white; `disk()` clamps the radius
to at least one pixel and emits a rounded rectangle with radius equal to half
its size.

Because the callback is data-driven from the current `board`, `last`, `hint`
and winning line, the app does not maintain a separate bitmap. Taffy/NSH
re-renders the Canvas when those derived values change, and the native bridge
replays the Canvas paint record for the frame.

### 36.5.5 Step 3: signals, actions and responsive UI in `App.tsx`

The application mounts a single window with the Widget++ renderer:

```tsx
import { Button, Canvas, Text, View, mount, signal, windowSize } from "nsh";
import { Window, currentWindow } from "nsh/desktop";

mount(() => <Window id="main" renderer="nsh-xwin">{App}</Window>);
```

On its first render the app sets the title once with
`currentWindow?.()?.set({title: "Gomoku"})` (guarded by a module-level `titled`
flag). All mutable game state is held in signals:

```tsx
const moves = signal<number[]>([]); // history; odd indices are black, even white
const human = signal(1);            // 1 = black, 2 = white
const level = signal(1);            // 0 Easy, 1 Medium, 2 Hard
const hint = signal(-1);
const pending = signal(0);          // side waiting for Restart confirmation
const timer = signal(0);            // pending AI timeout id
```

On every render the app derives the board from `moves()`:

```tsx
const history = moves();
const count = history.length;
const last = history[count - 1];
const board = empty();
history.forEach((i, n) => board[i] = 1 + n % 2);

const line = count ? winningLine(board, last) : [];
const over = line.length > 0 || count === 225;
const thinking = !over && count % 2 + 1 !== human();
const canUndo = count >= human();
```

Only signals actually read during render trigger invalidation. The `moves`
array is replaced rather than mutated, which makes stale callback checks
simple: a scheduled AI callback captures both its timer id and the moves array
it was scheduled for.

#### Scheduling the AI reply

`reply(position, sequence)` starts a 360 ms timer. The callback checks that the
timer is still current and that the move history has not changed:

```tsx
function reply(position: number[], sequence: number[]) {
  const id = setTimeout(() => {
    if (timer() !== id || moves() !== sequence) return;
    timer.set(0);
    const move = chooseMove(position, 3 - human(), level());
    if (move >= 0 && position[move] === 0) moves.set([...sequence, move]);
  }, 360);
  timer.set(id);
}
```

This avoids a stale AI move landing after Restart, Undo, or a side change.
`stop()` clears the timer and resets `hint`/`pending`.

#### Playing, undoing, hinting and restarting

`play(event)` is the Canvas press handler:

```tsx
function play(e?: { x: number; y: number; width: number }) {
  const i = intersection(e);
  if (over || thinking || pending() || board[i] !== 0 || history !== moves()) return;
  hint.set(-1);
  const next = [...history, i], position = board.slice();
  position[i] = human();
  moves.set(next);
  if (next.length < 225 && !winningLine(position, i).length) reply(position, next);
}
```

It rejects clicks outside the grid (`i === -1`), occupied points, the AI's
turn, an open restart prompt, and stale renders. It copies the board for the
AI snapshot, appends the human move, and schedules a reply only if the game
is not full and the move did not win.

`undo()` removes one or two entries so play returns to before the human's
last move, even if the AI was thinking:

```tsx
function undo() {
  if (!canUndo) return;
  stop();
  const n = history.length;
  moves.set(history.slice(0, n - ((n - 1) % 2 + 1 === human() ? 1 : 2)));
}
```

If the last move was the human's (the usual case), remove one; if the AI had
already replied, remove two. `stop()` cancels any pending AI timer first, so
Undo is safe during thinking.

Side requests and restarts use a small confirmation state:

```tsx
function request(side: number) {
  if (!canUndo || over) restart(side);
  else pending.set(side);
}
function restart(side: number) {
  stop();
  const next: number[] = [];
  human.set(side);
  moves.set(next);
  if (side === 2) reply(empty(), next);
}
```

If the game is fresh or finished, switching sides restarts immediately;
otherwise it stores the requested side in `pending` and shows Cancel/Restart.
When the human chooses White, `restart(2)` schedules an AI opening move on an
empty board, which the reply timer places at the center.

#### Layout and styling

`windowSize()` returns the client area; the app supports a narrow portrait
layout (480×640 design) and a wider desktop layout (870×610 design) selected
by `wide = width > height * 1.1`. A uniform scale factor fits the design into
the current window:

```tsx
const { width, height } = windowSize();
const wide = width > height * 1.1;
const s = Math.min(width / (wide ? 870 : 480), height / (wide ? 610 : 640));
const px = (v: number) => Math.round(v * s);
const box = (x: number, y: number, w: number, h: number) => ({
  position: "absolute", left: px(x), top: px(y), width: px(w), height: px(h)
});
```

This game chooses explicit absolute boxes for deterministic pixel geometry,
especially on the Canvas. It still uses Widget++ Tailwind classes where they
are a good fit: the root `flex-1 items-center justify-center` centers the
scaled design, buttons use `rounded-lg items-center justify-center` and
`text-center font-bold`, and the logo/banner Canvas surfaces use
`rounded-lg`. Classes and explicit `style` objects compose: explicit style
properties win when both set the same property.

The `button()` helper demonstrates accessibility labels, callback wiring and
enabled/disabled handling:

```tsx
function button(name: string, fn: () => void, x: number, y: number,
                w: number, h: number, bg: string, color: string, enabled = true) {
  return <Button class="rounded-lg items-center justify-center"
    accessibilityLabel={name} onPress={enabled ? fn : undefined}
    style={{ ...box(x, y, w, h), backgroundColor: enabled ? bg : "#e7e8df" }}>
    <Text class="text-center font-bold"
      style={{ fontSize: px(w < 75 ? 13 : 15), color: enabled ? color : "#98a299" }}>
      {name}
    </Text>
  </Button>;
}
```

`accessibilityLabel` doubles as the control name in the headless TSX test
harness and gives assistive technology a stable label. The bottom controls
adapt to state:

- normal mode: Undo, Hint/Hide hint, New game / Play again;
- pending restart: Cancel and Restart;
- Hint calls `chooseMove(board, human(), 2)` (Hard evaluator) and toggles on
  and off; it is disabled while the AI is thinking or the game is over;
- the move counter is displayed as `Move N`;
- on a wide layout, extra labels show difficulty, side and help text.

The layout is a single root View containing the board shadow, board Canvas,
panel Canvas logo/title/status banner, difficulty/side option groups and
action buttons. On narrow layouts, controls move under the board and
secondary labels are hidden. Because the whole UI is reconstructed from
signals, no manual `setText` or widget hiding calls are needed.

### 36.5.6 Testing the NSH app

#### Host-side logic and interaction tests

These run on the development machine with Node; they use the same Sucrase
compiler as the guest:

```sh
node system/xwin/apps/gomoku/tests/engine.js
node system/xwin/apps/gomoku/tests/game.js
```

What they cover:

- `engine.js`: winning lines in four directions, six-in-a-row overline wins,
  boundary rejection, center opening, immediate win/block, fork creation and
  defense, and that Hard differs from Medium in a midgame position.
- `game.js`: compiles the actual `Board.tsx`, `engine.ts` and `App.tsx` with
  `globalThis.compileTSX`, mocks `nsh` signals/timers/controls, renders the
  app, and drives the same press/timer interactions as the native UI:
  hint toggle, out-of-grid clicks, occupied points, moves while AI is
  thinking, Undo during thinking, Easy/Medium/Hard level selection, New game
  + Cancel, switching to White + Restart, AI opening, and switching back to
  Black. It also asserts that no Chinese characters leaked into UI labels
  (the in-guest font fallback is intentionally limited in tests).

#### QEMU end-to-end test

[`porting.qemu/test_gomoku.py`](../../porting.qemu/test_gomoku.py) boots a
disposable copy of the built rootfs, rewrites `etc/init.rd` to launch the
app, and drives the real guest with QMP input. Run:

```sh
python3 porting.qemu/test_gomoku.py --output /tmp/gomoku-test
```

The test:

1. Verifies `/apps/nsh/nsh`, `/apps/gomoku/gomoku`, and the TSX resources
   exist; copies the rootfs to a temporary image.
2. Starts the guest under QEMU with a serial log and waits for
   `nsh: loaded /apps/gomoku/res/App.tsx`.
3. Finds the board on the framebuffer by tracking the wood color `#edc384`
   and computes the grid pitch from the detected bounds.
4. Uses QMP mouse clicks at computed intersections and samples color regions
   for black stones (`#2b3332`), white stones (`#f7f5eb`) and hint markers
   (`#157864`).
5. Checks an AI reply, selects Hard and verifies the selected button color,
   plays three human turns, verifies Undo, Hint, New game + Restart
   confirmation, and (in native mode) White opening plus maximized/wide
   layouts.
6. Saves `before.png`/`reply.png`/`undo.png`/`missing-*.png` screenshots and
   `serial.log` under the output directory.

The same script with `--native` tests the standalone Widget++ Gomoku; see the
next tutorial. It verifies that the native app runs with NSH and the TSX
Gomoku removed from the disposable image, proving that `GomokuNative` has no
runtime dependency on NSH.

---

## 36.6 Tutorial 2: Building a native Gomoku with Widget++ and Tailwind CSS

This tutorial follows [`system/xwin/apps/GomokuNative`](../../system/xwin/apps/GomokuNative/),
the gold-icon standalone C++ application. It runs directly as a static ELF,
without QuickJS or NSH, and uses Widget++'s native Tailwind-style utilities
for its visual design.

### 36.6.1 Runtime shape and build files

| File | Responsibility |
|---|---|
| [`Game.h`](../../system/xwin/apps/GomokuNative/Game.h), [`Game.cc`](../../system/xwin/apps/GomokuNative/Game.cc) | Rules, board state, AI, undo, hint, difficulty, restart confirmation |
| [`main.cc`](../../system/xwin/apps/GomokuNative/main.cc) | Drawing, custom widgets, RootWidget layout, event handling, timers, window setup |
| [`Makefile`](../../system/xwin/apps/GomokuNative/Makefile) | Builds `GomokuNative` and installs `res/icon.png` |
| [`tests/game.cc`](../../system/xwin/apps/GomokuNative/tests/game.cc) | Host-side rules and AI unit tests |
| [`README.md`](../../system/xwin/apps/GomokuNative/README.md) | User controls, build and test commands |

`GomokuNative` is built by the normal X application build even without
`NSH=yes` (the app Makefile always lists `GomokuNative`); `NSH=yes` additionally
builds `nsh` and the TSX `gomoku`. The native application needs only its
executable and `res/icon.png` at runtime. Both games can be installed together
because their resource directories and launchers are distinct.

Build and run:

```sh
make -C porting.qemu/kernel QEMU_MEM=1024
make -C porting.qemu/system x -j1          # native app only
# or, to include NSH and the TSX Gomoku as well:
make -C porting.qemu/system x NSH=yes -j1
```

Inside the guest launch **GomokuNative** from Applications or run
`/apps/GomokuNative/GomokuNative`. On startup it prints
`GOMOKU_NATIVE_READY` to standard output/serial for test synchronization.

### 36.6.2 Sharing the model, keeping native semantics

`Game.h` is a small, testable model:

```cpp
class Game {
public:
    int board[225] = {};
    bool winning[225] = {};
    int count = 0, last = -1, hint = -1, level = 1;
    int human = 1, pending = 0, winner = 0;

    bool over() const { return winner != 0 || count == 225; }
    bool thinking() const { return !over() && count % 2 + 1 != human; }
    bool canUndo() const { return count >= human; }

    void play(int index);
    void reply();
    void undo();
    void toggleHint();
    void setLevel(int difficulty);
    void request(int side);
    void confirm();
    void cancel() { pending = 0; }
private:
    int history[225] = {};
    void place(int index);
    void restart(int side);
};
```

`Game.cc` mirrors the TSX engine's rules and heuristics:

- `markLine()` walks in the four directions and marks every cell of a run of
  five or more as winning; it returns true as soon as a run is found.
- `evaluate()` counts each five-cell window through an empty point, with the
  same `{0, 2, 40, 1200, 1000000}` weights and the same `forced` double-threat
  detection (`forkThreat = -2`).
- `Move::score()` uses fixed-point `10 * attack + 9 * defense`, equivalent to
  the TSX `attack + 0.9 * defense` without floating point in the hot loop.
- `choose()` preserves row-major tie order with an insertion sort, returns an
  immediate win first, blocks an immediate loss next, then implements Easy
  (random among top up to 8), Medium (first candidate), and Hard (fork first,
  then penalize the top 10 candidates by the opponent's best reply).
- `Game::play/reply/undo/toggleHint/setLevel/request/confirm` enforce the
  same turn, undo, hint and confirmation rules as the TSX app. `undo()` pops
  until the next player is the human again; `request()` asks for confirmation
  only when a game is in progress and not over.

This deliberate duplication keeps the native app self-contained while giving
both implementations identical gameplay. If you modify one engine, mirror the
change in the other and run both test suites.

### 36.6.3 Custom widgets and native Tailwind styling

The native app has three widget types:

1. **`Badge : public Widget`** — a small rounded square that either draws a
   two-stone logo or the current turn/winner stone.
2. **`Board : public Widget`** — the interactive wooden board and stones.
3. **`Match : public RootWidget`** — owns the `Game` and composes labels,
   buttons, panels and custom widgets.

#### Styling a custom widget with `paintStyle`

`Badge` demonstrates the Widget++ integration point:

```cpp
class Badge : public Widget {
    const Game& game;
    bool logo;
    void onRepaint(graph_t* g, XTheme* theme, const grect_t& a) override {
        if (logo) {
            paintStyle(g, theme, a); // rounded-lg bg-[#193f36]
            stone(g, a.x + rounded(.61*a.w), a.y + rounded(.39*a.h), .26*a.w, 2);
            stone(g, a.x + rounded(.38*a.w), a.y + rounded(.63*a.h), .27*a.w, 1);
        } else {
            stone(g, a.x + a.w/2, a.y + a.h/2, .45*a.w,
                  game.over() ? game.board[game.last] : 1 + game.count % 2);
        }
    }
public:
    Badge(const Game& game, bool logo) : game(game), logo(logo) {
        if (logo) setClass("rounded-lg bg-[#193f36]");
    }
};
```

`paintStyle()` paints the background, border, radius, gradient or shadow
resolved from the widget's classes inside the passed rectangle. The custom
draw code runs afterward, so the stones sit on top of the styled background.
The non-logo badge has no class and uses its legacy path, drawing only the
stone. If you need access to resolved properties, call `computedStyle()`
(which returns `nullptr` when no style is bound).

#### The custom board widget

`Board` draws the entire board procedurally. Unlike `Badge`, it does not call
`paintStyle()` because its complete appearance is custom:

- rounded outer frame `#ab7043`, inner surface `#ffe1a4`, grain layer
  `#edc384` with deterministic streaks;
- 15 grid lines (`#754b2b` at the borders, `#946a40` inside) and edge ticks;
- five star points at the same indices used by the TSX board;
- hint markers, stone shadows, winning highlights and the latest-move dot.

Its input handling is equally direct:

```cpp
bool onMouse(xevent_t*) override { return true; }
int hit(int x, int y) {
    auto p = getInsidePos(x, y);
    if (area.w < 32) return -1;
    int col = rounded(p.x * 16. / area.w) - 1;
    int row = rounded(p.y * 16. / area.w) - 1;
    return col >= 0 && col < 15 && row >= 0 && row < 15 ? row * 15 + col : -1;
}
```

`getInsidePos` converts window coordinates to widget-local coordinates;
`area` is the widget's current rectangle assigned by `Match::sync()`.
Returning `true` from `onMouse` consumes the event so the default Widget++
mouse behavior does not interfere; `Match` wires a single event function for
the board and buttons.

### 36.6.4 Composing the native UI with Tailwind utilities

`Match` is a `RootWidget` using Widget++'s fixed container layout so it can
implement its own responsive placement and board scaling:

```cpp
class Match : public RootWidget {
    Game game;
    uint64_t due = 0;
    Board* board = new Board(game);
    Badge* logo = new Badge(game, true);
    Badge* turn = new Badge(game, false);
    Blank *shadow = new Blank, *banner = new Blank, *rule = new Blank,
          *levels = new Blank, *sides = new Blank;
    Label *title = new Label("Gomoku"), *status = new Label, *moves = new Label,
          *player = new Label, *difficulty = new Label("AI difficulty"),
          *color = new Label("Play as"), *help = new Label("Five in a row wins");
    enum Action { Easy, Medium, Hard, Black, White, Undo, Hint, NewGame,
                  Cancel, Restart, Actions };
    LabelButton* buttons[Actions];
    double scale = 1;
    int px(double n) const { return rounded(n * scale); }
    ...
};
```

The constructor sets the root background with a utility class and creates
all widgets and buttons with IDs:

```cpp
Match() {
    setType(Container::FIXED);
    setClass("bg-[#faf8ef]");
    shadow->setClass("bg-[#d2bf9e] rounded-2xl");
    rule->setClass("bg-[#66847b]");
    levels->setClass("bg-[#e3e9df] rounded-lg");
    sides->setClass("bg-[#e3e9df] rounded-lg");
    auto event = [](Widget* w, xevent_t* e, void* context) {
        static_cast<Match*>(context)->click(w, e);
    };
    board->setEventFunc(event, this);
    Widget* widgets[] = { shadow, board, logo, title, banner, turn, status,
        moves, rule, player, difficulty, color, help, levels, sides };
    for (auto widget : widgets) add(widget);
    const char* names[] = { "Easy", "Medium", "Hard", "Black", "White",
                            "Undo", "Hint", "New game", "Cancel", "Restart" };
    for (int i = 0; i < Actions; i++) {
        buttons[i] = new LabelButton(names[i]);
        buttons[i]->setID(i);
        buttons[i]->setEventFunc(event, this);
        add(buttons[i]);
    }
}
```

#### `sync()`: responsive geometry plus dynamic utility classes

`sync()` runs after every state change and on resize. It chooses a wide
layout when `area.w > area.h * 1.1`, computes a uniform scale from the design
sizes (870×610 wide, 480×640 narrow), and positions widgets with `setArea()`.
The same function updates visual classes:

```cpp
banner->setClass(game.over() ? "rounded-lg bg-[#994324]"
                             : "rounded-lg bg-[#193f36]");
```

Text widgets use a helper that appends a dynamic pixel font size to a class
string:

```cpp
auto style = [&](Widget* widget, int size, const char* classes) {
    char buffer[256];
    snprintf(buffer, sizeof buffer, "text-[%dpx] %s", px(size), classes);
    widget->setClass(buffer);
};
auto label = [&](Label* item, int x, int y, int w, int size, const char* classes) {
    style(item, size, classes);
    box(item, x, y, w, size + 7);
};
```

The arbitrary-value syntax `text-[Npx]` lets the same label look right at
different window scales. Labels use classes such as:

```text
text-left text-[#193f36] font-bold
text-left text-[#faf8ef] font-bold
text-center text-[#ffe2a6]
text-left text-[#64756a] font-bold
```

Buttons are styled with a normal/active/disabled state vocabulary:

```cpp
auto button = [&](int i, double x, double y, double w, int h,
                  const char* classes, bool enabled = true) {
    auto b = buttons[i];
    box(b, x, y, w, h);
    enabled ? b->enable() : b->disable();
    char buf[192];
    snprintf(buf, sizeof buf, "rounded-lg text-center font-bold %s",
             enabled ? classes : "bg-[#e7e8df] text-[#98a299]");
    style(b, w < 75 ? 13 : 15, buf);
};
```

Examples of the utility strings passed in:

- soft secondary button: `bg-[#dceae1] text-[#193f36] hover:bg-[#cce4d6] active:bg-[#b2d8c3]`
- primary action button: `bg-[#193f36] text-[#faf8ef] hover:bg-[#205b4f] active:bg-[#16755d]`
- selected segment: `bg-[#16755d] text-[#faf8ef] active:bg-[#193f36]`
- unselected segment: `bg-[#e3e9df] text-[#64756a] hover:bg-[#d2e1d7] active:bg-[#bdd7c7]`
- destructive confirm button: `bg-[#a24b2a] text-[#faf8ef] active:bg-[#853718]`

The `hover:` and `active:` variants are resolved by Widget++ from pointer
state; `enable()`/`disable()` toggles the `Disabled` state bit. When the
button is disabled, `sync()` also swaps in muted colors so the disabled state
is unmistakable even on the custom palette. `RootWidget` also switches
dark-mode styling via `setStyleTheme(true)`; this game uses an explicit
light palette with arbitrary colors so its appearance is stable on the
default desktop. For an app that wants theme-aware colors, use semantic
roles (`bg-surface`, `text-primary`, `bg-accent`, `text-on-accent`,
`border-line`) and call `setStyleTheme()` when the system theme changes.

The option groups (`Easy/Medium/Hard` and `Black/White`) are laid out by an
small helper that divides the group width into equal segments and calls
`button()` with the selected/unselected classes. `sync()` also:

- hides/shows wide-only labels (`rule`, `player`, `difficulty`, `color`,
  `help`) and swaps between normal buttons and Cancel/Restart when
  `game.pending` is set;
- updates `status` from game state (`Restart?`, `You win!`, `AI wins`,
  `Draw`, `AI thinking`, `Hint shown`, or `Your turn`);
- updates `moves` with `Move N` and disables Undo when `!game.canUndo()`;
- calls `update()` to request a repaint.

Because native layout is manually driven, `setType(Container::FIXED)` is
important: Widget++ keeps the explicit `setArea` positions inside this
container. Tailwind classes still provide color, radius, typography, borders,
state variants and gradients/transitions; flex/grid classes would be used if
the app let Widget++ arrange children instead of implementing a custom
responsive board layout.

### 36.6.5 Events, timers and the window loop

`Match::click()` handles both board presses and button actions:

```cpp
void click(Widget* widget, xevent_t* e) {
    if (e->type != XEVT_MOUSE || e->state != MOUSE_STATE_CLICK ||
        e->value.mouse.button != MOUSE_BUTTON_LEFT) return;
    if (widget == board) {
        game.play(board->hit(e->value.mouse.x, e->value.mouse.y));
    } else {
        int action = widget->getID();
        switch (action) {
            case Easy: case Medium: case Hard: game.setLevel(action); break;
            case Black: case White:
                if (game.human == action - Black + 1) game.cancel();
                else game.request(action - Black + 1);
                break;
            case Undo: game.undo(); break;
            case Hint: game.toggleHint(); break;
            case NewGame: game.request(game.human); break;
            case Cancel: game.cancel(); break;
            case Restart: game.confirm(); break;
        }
    }
    if (!game.thinking()) due = 0;
    else if (!due || (widget != board && widget->getID() == Restart))
        due = kernel_tic_ms(0) + 360;
    sync();
}
```

Only left-click events are accepted; the board maps the window coordinate to
a cell; buttons dispatch by ID. If the game is waiting for the AI, a 360 ms
deadline is set in milliseconds from `kernel_tic_ms(0)`. Starting a new
restart can reset the deadline.

The window timer calls `onTimer()` at the rate configured on the `WidgetWin`:

```cpp
void onTimer(uint32_t, uint32_t) override {
    if (!due || kernel_tic_ms(0) < due) return;
    due = 0;
    if (game.thinking()) {
        game.reply();
        sync();
    }
}
```

`onResize()` calls `RootWidget::onResize()` first so the root's `area` is up
to date, then calls `sync()` to re-layout the responsive design.

The entry point creates a standard `WidgetWin` and runs the libx event loop:

```cpp
int main() {
    srand((unsigned)kernel_tic_ms(0));
    X x;
    WidgetWin win;
    grect_t d;
    if (!X::getDesktopSpace(d, 0)) return 1;
    int top = x_hidpi_size(32) - d.y;
    top = (top > 0 ? top : 0) + x_hidpi_size(40);
    int availW = d.w - 2 * x_hidpi_size(8), availH = d.h - top - 2 * x_hidpi_size(8);
    int w = availW < 480 ? availW : 480, h = availH < 640 ? availH : 640;
    if (w <= 0 || h <= 0) return 1;
    win.setRoot(new Match);
    if (!win.open(&x, -1, d.x + (d.w - w) / 2, d.y + top + (d.h - h) / 2,
                 w, h, "Gomoku Native", XWIN_STYLE_NORMAL, false)) return 1;
    win.setTimer(15);
    win.setVisible(true);
    puts("GOMOKU_NATIVE_READY");
    fflush(stdout);
    widgetXRun(&x, &win);
    return 0;
}
```

Key details:

- The window is centered below the desktop top area and clamped to the
  available screen space; it starts at 480×640 or smaller if the desktop is
  smaller.
- `win.setTimer(15)` drives the AI deadline (`onTimer`) and keeps repaint
  ticks available for styled widgets. If you add `transition-colors` or
  `animate-*` utilities to a native app, a window timer is required for the
  transitions/animations to advance.
- `GOMOKU_NATIVE_READY` is used by `test_gomoku.py --native` to know the UI
  is entering its event loop.

### 36.6.6 Testing the native app

#### Host rules and AI tests

```sh
c++ -std=c++14 system/xwin/apps/GomokuNative/Game.cc \
    system/xwin/apps/GomokuNative/tests/game.cc -o /tmp/gomoku-rules
/tmp/gomoku-rules
# -> Native Gomoku tests passed
```

The test covers:

- five-in-a-row in all four directions, overline wins, boundary rejection,
  draw detection and post-win move rejection;
- Easy/Medium/Hard AI opening at center, immediate win and immediate block,
  and a midgame where Hard differs from Medium;
- `Game` actions: hint, invalid indexes, turn state, undo before/after AI
  moves, pending side changes, cancel/confirm restart, and reset behavior.

#### QEMU end-to-end native test

```sh
python3 porting.qemu/test_gomoku.py --native --output /tmp/gomoku-native
```

In native mode, the test builds a disposable rootfs containing only:

- `apps/GomokuNative/GomokuNative`
- `apps/GomokuNative/res/icon.png`

It deletes `apps/gomoku` and `apps/nsh` from the guest copy before startup,
so the test fails if the native app accidentally relies on NSH. It then
launches the app via `init.rd`, waits for `GOMOKU_NATIVE_READY`, and uses
QMP framebuffer sampling and clicks to verify:

- a human move and AI reply;
- difficulty selection;
- Undo, Hint and New game + Restart confirmation;
- switching to White lets the computer open;
- maximizing the window produces the wide layout with a larger board;
- playing one move in the maximized wide layout updates the board correctly.

This test exercises the native Widget++ event loop, styling (including state
classes and dynamic class updates), layout scaling, timer-driven AI and
graph drawing together on AArch64 QEMU.

---

## 36.7 Choosing between NSH TSX and native Widget++

Both Gomoku apps implement the same game and share the same visual language,
but they target different development trade-offs:

| Concern | NSH TSX app (`gomoku`) | Native Widget++ app (`GomokuNative`) |
|---|---|---|
| Runtime | QuickJS-ng VM + NSH host + resources | Static ELF + `libwidget++`/`libx`/libgraph; no NSH |
| Source type | `.tsx`/`.ts` transformed in the guest | C++ compiled for AArch64 |
| Iteration | Change TSX/TS resources, relaunch; no relink | Recompile and relink |
| Layout | Taffy computes layout from styles + explicit absolute `style` boxes | Manual responsive geometry in `sync()`; Widget++ `FIXED` container |
| Styling | Widget++ Tailwind classes via `nsh-xwin` plus explicit styles | Widget++ Tailwind classes via `setClass` and `paintStyle` |
| Custom drawing | `Canvas` + `drawRects` callback | `Widget::onRepaint` with `graph_*` calls |
| State/events | Signals, functions, timers, controlled controls | `Widget` event callbacks, `RootWidget`, `WidgetWin` timer |
| AI | `engine.ts` | `Game.cc` with fixed-point scores |
| Tests | Node VM tests + QEMU framebuffer test | Host `Game.cc` tests + QEMU framebuffer test |
| Code size / footprint | Runtime and resources larger; no C++ rebuild for UI | Smaller deployment footprint; compiled binary |
| Best for | Rapid prototyping, rich controls, declarative UI, apps that change often | Small, self-contained high-performance utilities and existing Widget++ apps |

A practical workflow is to prototype the UI and interaction in NSH, then port
the stable model or performance-sensitive screens to native Widget++ if the
result must run without the runtime or start with lower overhead. Keeping
the Tailwind utility vocabulary shared makes that transition mostly mechanical.

---

## 36.8 Troubleshooting and design notes

### NSH

- **Build fails looking for `mario.o` or webview objects**: initialize the
  nested submodule:
  `git -C projects submodule update --init --recursive browser/libs/ewebview`.
- **Rust target missing**: run `rustup target add aarch64-unknown-none`;
  `NSH=yes` is only valid with `ARCH=aarch64`.
- **Slow first gallery selection**: lazy modules compile in the guest under
  TCG; allow time for the first launch.
- **TSX edits do not appear**: resources are read at launch; copy all matching
  TSX/TS files to the guest rootfs and close/reopen the app. Do not mix an old
  NSH binary with a different resource set.
- **Classes do nothing in an app**: ensure the outermost `Window` has
  `renderer="nsh-xwin"`. Explicit `style` values override class properties;
  `class` overrides `className` when both are supplied.
- **Native build required after style changes**: all C++ applications linking
  Widget++ must be rebuilt after updating Widget++ because `Widget`'s object
  layout changed. Unstyled controls still use legacy painting, but need the
  rebuild.
- **Animation or transition does not move**: native widgets need a window
  timer (`WidgetWin::setTimer`); TSX apps request frame ticks through the
  runtime when animations/transitions are live.

### Widget++ Tailwind utilities

- Use `setClass(nullptr)` to return a widget to legacy painting.
- `setStyle(const StyleProgram&)` and `RootWidget::setStyleSheet()` borrow
  strings/programs; keep them alive for the binding's lifetime.
- `computedStyle()` returns `nullptr` if no styling is bound; guard it before
  dereferencing.
- Unknown classes are skipped at runtime; use `stylec` to catch typos or
  unsupported utilities during the host build. `stylec` rejects empty class
  lists, invalid identifiers and unknown utilities.
- `text-[Npx]`, `bg-[#rrggbb]` and similar arbitrary values are useful for
  responsive/dynamic styles; runtime caching keeps repeated class strings
  cheap.
- Native transforms affect the control box, not whole-subtree/glyph textures;
  hit testing uses layout rectangles. Custom keyframes and arbitrary CSS
  files are not parsed. Overflowing/shadow changes can cause a full-window
  repaint.
- Selector scopes have safety caps (128 merged rules, 2048-byte selectors);
  keep sheets small on constrained guests.

### Game tests

- `test_gomoku.py` looks for specific colors in the framebuffer
  (`#edc384` wood, `#2b3332` black stone, `#f7f5eb` white stone, `#157864`
  hint). If you change the visual palette, update the test constants too.
- The QEMU tests use disposable images and QMP; no host network is needed.
  Serial logs and PNGs under `--output` show the exact state when a check
  fails.
- Run host tests first for logic/AI iteration; QEMU tests are slower but
  exercise the real libx/xserverd/Widget++/QuickJS stack.

---

## 36.9 Summary

NSH gives EwokOS an optional, native-windowed TSX application runtime:

- raw TSX compiles inside the guest with a checked-in Sucrase bundle;
- QuickJS-ng provides the VM, upstream NSH supplies the reactive model, and
  Rust supplies Taffy layout, the reactive version graph and Naga WGSL
  validation;
- Widget++ maps TSX controls onto retained native controls and acts as the
  bridge to libx/xserverd, input, fonts and graph drawing;
- a wide set of platform backends (sound, video, WebView, CPU shaders,
  storage generations, loopback sockets/WebSocket, desktop surfaces, tray,
  notifications and shortcuts) is available with explicit limits;
- Widget++ now carries a native Tailwind-style styling system shared by C++
  and `nsh-xwin` TSX, with utility classes, state variants, breakpoints,
  selectors, gradients, shadows, animations and transitions;
- the two Gomoku applications show both sides of the workflow: a complete
  TSX/Canvas/reactive app with a small native launcher, and a standalone
  C++ Widget++ app styled with Tailwind utilities.

For the upstream design and API details, read
[`system/xwin/apps/nsh/README.md`](../../system/xwin/apps/nsh/README.md),
[`system/xwin/libs/widget++/README.md`](../../system/xwin/libs/widget++/README.md)
and the source files linked above. For the graphics and library background, see
[13 Graphics and the Window System](13-graphics.md),
[18 Common Libraries](18-libs.md) and
[19 Extra Libraries](19-extra-libs.md).
