# Native Shell on EwokOS

This AArch64 port opens raw TSX files in native xserverd windows.
QuickJS-NG evaluates the bundled Sucrase compiler inside EwokOS. Sucrase
strips TypeScript and transforms JSX and imports on each launch. The
EwokOS host implements a subset of [Native Shell](https://nsh.dev/),
using the upstream Rust reactive graph and Taffy 0.16.0 for layout.

## Wayland windows

The separate `wlnsh` executable runs the same TSX, QuickJS, Taffy and widget
code on the standalone EwokOS Wayland desktop. One application uses
one Wayland connection. Each toplevel has a persistent software canvas. Widget++ sends up to 16 dirty
rectangles after the compositor releases the previous buffer. Resizes, the
first frame and renderers without rectangle information send full frames.
There is no requirement for a running X server.

Enable both `WAYLAND=yes` and `NSH=yes` in an AArch64 X application build
to install both executables and the shared runtime. For a separate client
build, start with a fresh source tree and a populated target SDK containing
the NSH dependencies, including FFmpeg, the web engine, Widget++ and the
current socket and libc libraries. From the repository root, with the
cross compiler and Node.js (tested with v22) in PATH, wolfSSL and zlib in
the SDK, and the locked Rust crates already cached, use

```sh
export ARCH=aarch64 ARCH_VER=v8 HW=8gen3 BSP_LFLAGS="-lbsp -ladreno"
export CARGO_NET_OFFLINE=true
make -C system/xwin/libs/ewwl all
make -C system/xwin/apps/nsh -o web-engine wayland
```

This writes `system/build_aarch64/8gen3/rootfs/apps/nsh/wlnsh` and its
`res` directory. The `-o web-engine` option uses the installed static web
libraries. Omit it to build them from the projects submodule. Use the
matching platform settings when targeting virt. Keep separate working
trees for different BSPs because object filenames share the AArch64 path.

The native shell launches `/apps/nsh/wlnsh`. With no arguments it runs
`/apps/nsh/res/App.tsx`. Pass `--gallery`, `--gomoku`, `--activity` or an
absolute TSX path to choose another application. The latter two named apps
need their existing `/apps/gomoku/res` and `/apps/activity/res` directories.
Run `python3 porting.qemu/test_wayland_nsh.py` from the repository root
against a standalone Wayland rootfs to exercise board moves, search text,
clipboard copy and paste, Gallery navigation and window closure.

### P5 startup and recovery

The Wayland build compiles bundled TS/TSX modules on the host and embeds
compressed JavaScript and the matching runtime.js and desktop.js in wlnsh.
Editing either runtime script requires a rebuild. A P6 wlnsh can use the
unchanged P5 resources on disk, including XWin's original desktop.js. A launch checks the installed compiler.js digest, then
each imported module's path, source digest and decompressed code digest.
Changed source or damaged entries use the installed compiler on demand.
A changed or unavailable compiler disables all cache hits. Keep compiler.js
and the original source tree installed for fallback. To bypass the cache,
set `NSH_SOURCE_ONLY=1` in the guest process environment. No cache writes
are needed. JavaScript execution errors propagate without replaying effects.
XWin retains its own interpreter and resource loading path.

Build both commands above with `EW_P5_TRACE=yes` for startup stages,
exclusive module timings in microseconds (`P5_CACHE`) and pixel copy counts.
Add `EW_P5_FULL=yes` to the libewwl build and relink wlnsh for a full-copy
baseline. Omit these flags and rebuild both to restore the default mode.
The client waits for socket activity or the next frame deadline. Closing an
auxiliary toplevel removes just that window. An already displayed main window
can reconnect up to eight times with backoff while retaining JavaScript
state. A refused initial connection exits with failure. An explicit close
exits normally and cancels retries.

With the target SDK environment still exported, a native QEMU image and
the trace build without forced full copies, run the following from the
repository root. Supply `--root`, `--kernel` and `--wlnsh` if using separate
outputs. The recovery and rejection cases build a temporary test compositor using the
same SDK. Only disposable copies of the guest rootfs are modified.

```sh
make -C system/xwin/libs/ewwl EW_P5_TRACE=yes probes
python3 porting.qemu/test_wayland_runtime.py
python3 porting.qemu/test_wayland_runtime.py --compiler-change
python3 porting.qemu/test_wayland_runtime.py --recovery --palette system/xwin/libs/ewwl/aarch64/palette
python3 porting.qemu/test_wayland_runtime.py --reject-start
python3 porting.qemu/test_wayland_runtime.py --windows
```

Ctrl+C copies the focused Widget++ single-line editor's contents. Ctrl+V
inserts ASCII and CJK text supported by the existing NSH key handler.
The backend leaves absolute placement, stacking and global shortcuts to
the compositor. Desktop state reports surface-local bounds. Tray positioning
and preedit rendering are currently unsupported.

### P6 shared windows

On the native P6 compositor, `Window.open` creates an independent toplevel
on the main connection. Opens requested during module evaluation or the
first render wait for the parent configure. The host accepts up to twelve
windows per application, including the main one. All windows share signals.
Each has its own event queue, focus, frame callback and software buffer.
Pass the parent's string id and set `modal: true` to block input to that
parent while the dialog is visible.

```tsx
import { View } from "nsh";
import { Window } from "nsh/desktop";

const dialog = Window.open(() => <View style={{flex:1}}/>, {
  id:"preferences", title:"Preferences", kind:"dialog", parent:"main",
  modal:true, defaultSize:{width:420,height:280}
});
dialog.on("close", () => { /* release dialog-only resources */ });
```

Use `win.setMode("maximized")`, `win.setMode("fullScreen")` or
`win.setMode("normal")` for asynchronous state requests. Use `win.minimize()`
and `win.restore()` to hide and activate. Read `win.state()` for the current
mode, size, visibility and focus. Closing the main NSH window exits the app.
After a transport failure only the main window is recreated. A new
`Window.open` can recreate any auxiliary UI required by the application.
The `--windows` probe checks modal input routing and all of the above
state transitions on a 2560×1440 QEMU display. The recovery probe checks
that a compositor-initiated child close uses the same client connection
and leaves the main window interactive.

## Using Widget++ with nsh-xwin

Set `renderer="nsh-xwin"` on the outermost `Window` from `nsh/desktop`.
The installed Gallery entry automatically selects nsh-xwin for all its
windows, including tray menus and notification popups. Other applications
without this option keep the default renderer. Both paths share QuickJS signals,
Taffy layout, and the XWin event loop. A control lives inside its window.
Adding a button does not create a separate xserverd window.

Use `class` or `className` for [Widget++ utility styles](../../libs/widget++/README.md).
Explicit TSX styles override the class properties. The native resolver supplies
state variants, palette colors and responsive rules before Taffy measures the
tree. Run `node tests/widget-style.js` to test the TSX bridge.

The [effects example](tests/Effects.tsx) combines scoped selectors, radial and
conic gradients, all four built-in motion utilities, a shadow and a button
color transition. Run `node tests/widget-effects.js` for the runtime checks.
After rebuilding the virt image with NSH enabled, run
`python3 tests/effects_qemu.py --output /tmp/nsh-effects` here. On Apple
Silicon add `--hvf`. The test installs the example in a temporary image,
clicks the button and checks successive framebuffer samples for movement,
opacity, color interpolation and shadow falloff. See `samples.json` and
the numbered frames in the output directory.

The Widget++ backend batches layout and drawing per window. During a render,
signal and synchronous computed reads subscribe the current component to
future changes. A render after multiple writes replays the outermost dirty
regions in document order. A retained sibling keeps its JS nodes and hook
state. When a controlled widget rejects an edit, the native host still gets
the authoritative value. A paint-only clock tick can bypass TSX entirely.

Both `<Component/>` and function children such as `{App}` can define regions.
Read a signal in the smallest component that needs it. Reading it in the
parent to construct a prop will invalidate the parent. Use stable keys for
conditional siblings. Use `untracked(fn)` for incidental reads. A synchronous
`computed(fn)` can keep its value when the callback stays identical. A new
closure can capture different props. To reuse its value across replays,
pass an array of **all non-reactive captures**, e.g.
`computed(() => price() * rate, [rate])`. Entries compare with `Object.is`.
Signals read during evaluation still invalidate the result. The array
extension applies only to synchronous computations.

Focus and scroll changes invalidate their component boundary. Popup
producers and the trailing overlay replay together. Resize, active style
selectors, transitions and incompatible structural edits can still require
a root render. On a stable local edit, the renderer checks just the affected
layout inputs and retains wrapped text outside those spans. The native
Taffy tree updates changed styles and intrinsic text sizes, rebuilding on
incompatible topology and clearing on surface switches.

Static paint records survive while geometry, text lines, inherited clipping
and transforms remain stable. Canvas callbacks still run by default. The
renderer can reuse matching path strings and ellipse samples. Set
`cachePaint={false}` to opt a subtree out of paint reuse.

The host advertises `nativeXwinSparse === 1` for compact submissions.
Only changed and touched rows cross the JS boundary. Stable trees update
their controls in place. Structural changes rebind in order using retained
rows. Older hosts receive dense batches and a cache miss forces a complete
submission. `nativeXwinStats()` exposes cumulative `sparseFrames`,
`sparseRows` and `patchFrames`. Damage intersection still scans native
records. Clock-only frames keep the motion-layer path.
When a control moves or disappears, the renderer also invalidates its old
clip and redraws intersecting layers in order. Resizing invalidates the
cache. Shader, terminal, WebSurface, Video and Plot frames use immediate
painting because their backing content can change independently of TSX.

Local repaint can cover several rectangles. XWin receives their bounding
rectangle. A clean frame skips painting and submits a one-pixel region
because an empty damage report means a full frame in libx. Asynchronous
presentation still copies the full canvas. See the [benchmark guide](tests/BENCH.md)
for the measured boundaries and the three renderer modes.

| TSX content | Widget++ implementation |
| --- | --- |
| View, Text, Button | Fixed containers, styled Blank, Label and Button |
| Input, TextView | EditLine for single-line editing, Text and styled children for documents |
| Switch, Checkbox, Toggle, Radio | SwitchButton with state supplied by the TSX owner |
| Slider | Slider with pointer capture and a normalized position |
| List, ScrollView, DataTable | List, Scrollable and Grid with Taffy-sized rows and cells |
| Tree | Tree containing TreeNode models and clickable rows |
| Menu | Inline List with MenuItem models and Button selection |
| Canvas, Image, Plot, Shader, WebView, Video | Styled drawing surfaces backed by the existing engines |

Complex components can combine multiple widgets. The JS runtime remains
responsible for controlled values, application callbacks and composition.
The native host keeps a separate tree per window and reuses compatible
controls in sibling order. `nativeXwinStats().types` gives live control
counts and cumulative paint and event counts per kind in the current window.

See [xprocs](../xprocs/res/App.tsx) for a complete application. It uses
`View` for panels, `Text` for labels, `Button` with `onPress` for sortable
headers and rows, and a controlled `Input` with `value` and `onChange` for
the search field. The process table nests a `List` in a `ScrollView`.
Its `onWheel` handler changes pages, so a selected snapshot stays fixed
while browsing. The CPU history uses `Canvas` with `drawRects` for drawing
in client pixels. Its press coordinates select a historical sample.

Deploy the NSH executable and matching JS resources together before
updating the application's TSX. Close and reopen the app to load them.
Run the [xprocs interaction tests](../xprocs/README.md) on the virt build.

## Build and run

From the repository root, put the EwokOS AArch64 cross tools
(`aarch64-none-elf-*`), Python 3, Cargo and Rust on PATH. The tested environment
uses GCC 14.2.1, Rust 1.96.0 and 16 KiB guest pages. Cargo fetches the
locked dependencies on the first build. The compiler is checked in, so
only rebuilding [compiler.js](qjs/README.md) requires Node and npm.

```sh
git submodule update --init projects
git -C projects submodule update --init --recursive browser/libs/ewebview
rustup target add aarch64-unknown-none
make -C porting.qemu/kernel QEMU_MEM=1024
make -C porting.qemu/system x NSH=yes -j1
```

Use a clean build when changing the kernel memory size or upgrading
from an older xserverd. Recompile every xserverd object after changing
its internal window structures. The serial build avoids competing
installs of curses headers during a fresh parallel SDK build. The X build puts
`apps/nsh/nsh` and its icon under `porting.qemu/system/build_aarch64`.
NSH is opt-in so regular X builds do not require Rust. In a running EwokOS
X session, open nsh from xapps or run `/apps/nsh/nsh` in xterm.

Run these commands separately inside EwokOS. The default app is Counter.
Press its red and green buttons to change the count and view recent values.
Keyboard Capture logs key transitions. Try Tab and Space. Use the title
bar to close it because this example captures Escape.

```sh
/apps/nsh/nsh
/apps/nsh/nsh /apps/nsh/res/Keyboard.tsx
/apps/nsh/nsh /home/misa/App.tsx
```

The last command expects your own TSX file at the given guest path.
Changes to TSX take effect on the next launch without relinking the app.
Relative imports resolve below the entry directory. Use an explicit
`.tsx` or `.ts` extension, or omit it to try those suffixes in that order.
Each resolved module is cached for the lifetime of this process.
Only run trusted source. The interpreter has resource limits but does
not implement the upstream signed package and capability system.

## Gallery

Run any one of these commands in the guest X session.

```sh
/apps/nsh/nsh /apps/nsh/res/gallery/App.tsx
/apps/nsh/nsh --gallery
/apps/nsh/nsh --gallery Accordion
/apps/nsh/nsh --gallery Tabs
/apps/nsh/nsh --gallery Shader
/apps/nsh/nsh --gallery WebView
/apps/nsh/nsh --gallery Video
/apps/nsh/nsh --gallery "Standard APIs"
```

Both entry forms load the unmodified official Gallery TSX. The optional
demo name overrides `NSH_GALLERY_DEMO`, which defaults here to `Switch`.
Gallery may briefly show Stocks while its asynchronous selection resolves.
Allow time for the first compilation under TCG. The guest compiles the
shared UI and lazy imports on demand. Gallery uses a dedicated 4 MiB
AArch64 stack with a 2 MiB QuickJS stack budget and a 64 MiB JS heap limit.
Other TSX applications use a 1 MiB stack with a 512 KiB QuickJS budget.
The normal desktop session and kernel keep their existing stack sizes.

Turn Notifications off to see Badges and Previews become disabled.
Enter `accordion` in Search demos, choose Accordion and click the second
FAQ question. The first answer collapses and the event reads `FAQ: returns`.

## Rendering and IPC

The libx event loop dispatches clicks and keyboard events to QuickJS.
Signal values live in JavaScript. The Rust graph tracks their versions
and invalidates the window. On repaint, the host measures labels with
EwokOS fonts, builds a Taffy tree and uses the computed rectangles for
both painting and hit testing. The canvas is borrowed only for that frame.

libx handles shared window buffers and presentation through /dev/x. The
default desktop uses asynchronous delivery. With fps_async disabled,
libx negotiates IPC_IO_FRAME and waits for PX_PRESENT when available.
The normal application honors the existing libx fallback policy.

## Verification

With qemu-system-aarch64 and mke2fs on PATH, run both modes after building.
The tests use disposable copies of the root filesystem and no networking.

```sh
make -C system/xwin/apps/nsh ARCH=aarch64 HW=virt test-rust
python3 porting.qemu/test_nsh.py --edit-tsx
python3 porting.qemu/test_nsh.py --sync
python3 porting.qemu/test_nsh.py --modules
python3 porting.qemu/test_nsh_gallery.py --output /tmp/ewok-gallery
python3 porting.qemu/test_nsh_keys.py --log /tmp/ewok-keys.log
python3 porting.qemu/test_nsh_gallery_all.py --interact --xwin --output /tmp/ewok-pages
python3 porting.qemu/test_nsh_gallery_controls.py --output /tmp/ewok-controls
python3 porting.qemu/test_nsh_sparse.py --log /tmp/ewok-sparse.log
python3 porting.qemu/report_nsh_gallery.py /tmp/ewok-pages
python3 porting.qemu/test_nsh_loopback.py --output /tmp/ewok-loopback
python3 porting.qemu/test_nsh_video.py --output /tmp/ewok-video
python3 porting.qemu/test_nsh_wgsl.py --output /tmp/ewok-wgsl
python3 porting.qemu/test_nsh_sound.py --output /tmp/ewok-sound
python3 porting.qemu/test_nsh_desktop.py --output /tmp/ewok-desktop
python3 porting.qemu/test_nsh_storage.py --output /tmp/ewok-storage
python3 porting.qemu/test_nsh_custom.py --output /tmp/ewok-custom
python3 porting.qemu/test_nsh_utilities.py --log /tmp/ewok-utilities.log
```

The guest runs `/apps/nsh/nsh --smoke` and evaluates the original
`App.test.tsx` against the mounted app. The test presses +1, +1 and −1
through libx, then checks the count and history. The runner checks the
pixel hashes, frame capability, presentation mode and IPC audit.
`--edit-tsx` boots a second copy with the initial count changed to 40
and the expected result to 41. Both boots use the same executable.
`--modules` splits the example into three files in a temporary image
to test relative paths, duplicate imports and a cycle. For an additional
host check, run `node tests/modules.js` from this application directory.

The Gallery runner uses the virt desktop at 2560 × 1440 with a virtio
tablet. It saves PNG screendumps and the serial log, verifies both
Notifications transitions and checks for changed pixels in the content
pane. Its `--gallery-test` guest option logs visible labels and presses.
Use that option only with test inputs. Normal launches omit those logs.

On an Apple Silicon Mac, add `--hvf` to the keys and all-pages commands.
Use `--jobs 4` for parallel guests or `--pages Shader Video "Standard APIs"`
to repeat a selection. The all-pages test creates a separate disk per
entry. It appends a test observer to the temporary JS runtime, checks
the sidebar selection, module read, lazy component and visible content,
and records serial output, screenshots and content hashes in the output
directory. With `--interact`, the runner sends QMP input and checks
the response defined in [actions.js](tests/actions.js). Add `--xwin` to
check native painting against submitted controls by type and require
Widget++ event delivery during the interaction. Inspect `pages.jsonl` for
the native hits, results and before/after image hashes. The observer
reads mounted labels, accessibility state and painted text. A label
can be below the viewport. This checks a representative action for
each demo. It does not cover every control or every backend side effect.
Without this flag the runner checks startup and rendering only.

Add `--work-counts` alongside `--interact --xwin` to collect component work
in the frame that first satisfies each interaction assertion. The optional
probe instruments only the guest copy. Inspect `work` in `pages.jsonl` for
root visits, JSX functions, sidebar rows, computed evaluations and retained
JS nodes. Sound can succeed on PCM output without a matching visual frame.
Use a separate build without work counters for timing.

The separate controls test selects New document in the File menu, opens
and closes a branch in the file tree, and drags the Volume slider through
intermediate positions before checking its released value.
The keys test injects all 22 key transitions of `colorshello`
in one QMP call and checks both the XIM events and the search text.
The virt keyboard queues changes, including empty release snapshots.
The virt X startup profile enables ordered delivery with `vkeybd -q`.
Rebuild the virt X system to install both keyboard drivers and the new
startup profile. Replacing only the NSH application leaves input unchanged.

Open `/tmp/ewok-pages/index.html` with its sibling PNG and log files.
The loopback test builds a guest-only echo program and adds it to a
temporary disk. A single-port QEMU hub provides a network device with
no host or external connection. The test invokes all seven Standard APIs
card handlers, then checks the rendered strings and the
server logs for the TCP, module WebSocket and global WebSocket exchanges.
It does not inject mouse events. Keep the AArch64 compiler on PATH.

From this directory, run the host checks with Node.

```sh
node tests/keyboard.js
node tests/xwin.js
node tests/widget-controls.js
node tests/reactive.js
node tests/reactive-switch.js
node tests/reactive-input.js
node tests/layout-retained.js
node tests/local-press-fallback.js
node tests/local-press-check.js Tailwind
node tests/local-press-check.js Animations
node tests/base.js
node tests/render.js
node tests/input.js
node tests/plot.js
node tests/terminal.js
node tests/media.js
node tests/standard.js
node tests/gallery.js Switch
node tests/gallery.js DataTable
node tests/gallery.js --all
node tests/gallery.js --verify /path/to/longbridge/nsh
```

The Node Gallery harness uses simulated geometry for module and component
checks. Use the QEMU test to exercise QuickJS, Taffy and xserverd together.
The DataTable test requests row 500,000 and checks that the visible
page survives subsequent paints without a new invalidation. The full
scan checks lazy loading and text output for each entry and exits
nonzero for any unavailable demo. The source check requires an upstream
checkout containing the exact commit listed below.

## Compatibility and sources

The host implements reactive signals, computed values,
effects, conditional JSX, module loading, timers and a subset of NSH
platform APIs. The EwokOS implementation of `nsh/base` includes form
controls, menus, tabs, accordions, trees, calendar selection and paged
tables. Plot supports lines, areas, bars, rings and basic axes. Terminal
displays ANSI output and sends keys to the example's TSX program.
Scroll and List use clipped viewports. Text wraps after Taffy
assigns widths. The renderer rebuilds the tree on redraw, so signal
creation order must remain stable within each component.

### Gallery backends

* **Shader** parses new WGSL fragments in the guest with Naga 30 and
  interprets the validated IR on the CPU. The eight bundled shaders
  also have precompiled C++ fast paths. Dynamic fragments can use
  scalar and vector math, uniforms, functions, branches, loops, switch,
  matrix products, fixed arrays and texture sampling. The evaluator
  has instruction limits. Local arrays hold up to 16 scalar components
  and uniform arrays can hold up to 256 vec4f values. Derivatives and
  some builtins remain unsupported. Backdrop sampling uses the captured
  content surface.
  The WGSL test loads a new TSX shader and checks pixel values after
  a uniform change and a texture channel swap.
* **WebView** embeds EWebView with Gumbo, litehtml and a separate
  Mario JS VM for inline content. The Gallery uses HTML snapshots
  for two URLs. Live HTTP requests require a networked guest and
  an explicit `network={true}` prop. Scripts are disabled on URL pages.
* **Video** uses the projects submodule's FFmpeg port to play local H.264
  and AAC, including the original MDN MP4. Initialize the submodule with
  `git submodule update --init projects` before building. See
  [media details](res/MEDIA.md) for scope, provenance and guest tests.
* **Sound** loads short 16-bit PCM WAV cues from resources or bytes.
  The guest mixes up to 16 voices. The sound test presses all ten
  Gallery cues and checks the frame counts, levels and WAV device output.
* **Desktop** supports up to 12 xserverd surfaces per process. The tray
  uses an always-on-top icon window with a popup menu. Fullscreen uses
  window maximization. Global shortcuts support Ctrl+Alt plus one letter.
  The desktop test opens a document, clicks Export inside it, opens the
  tray panel, and checks shortcut delivery after focus changes and again
  after unregistering.
* **Notifications** uses a local consent prompt and session-scoped
  popup windows. The QMP test grants permission in the disposable guest,
  shows, removes and replaces a notification and clicks the replacement.
* **Storage** alternates two generations of entry-specific data under
  the guest user's `~/.nsh`. If there is no writable private home, a
  diagnostic indicates that storage is process-local. The storage test
  uses debugfs on its disposable image to set the guest user's directory
  ownership. It types a note, boots the same disk a second time and
  checks the restored text and launch count.
* **Standard APIs** includes NSH Web Buffer and POSIX path, URL and
  URLSearchParams via core-js, Punycode, wolfSSL digest and HMAC
  (SHA-1, SHA-256, SHA-384, SHA-512, MD5), CRC32/CRC32C, WebCrypto
  digest, gzip, deflate and raw deflate with callback forms, process
  events and file operations under `/tmp/nsh`. Hash and compression inputs
  and decompressed output are capped at 1 MiB. Brotli and Zstandard
  are unavailable. Secure random methods report
  `ERR_FEATURE_UNAVAILABLE_ON_PLATFORM`. Only `crypto.randomUUID`
  retains a legacy session identifier for Gallery compatibility.
  The guest data directory is volatile. Session UUIDs use the guest's
  limited entropy source and must not be used as secrets. Subprocesses
  support echo and cat with at most 256 bytes of input. Gallery denies
  host exit. TCP and WebSocket clients can connect to eight distinct
  guest loopback ports in the range 1024–65535. The demo needs echo
  servers on 9876 and 9877. WebSocket payloads are limited to single
  frames of up to 65535 bytes. The file API includes recursive mkdir
  and removal, append and copy. Buffer supports UTF-8, hex and base64.

This is a partial implementation. Nested text is flattened, only a
subset of Flexbox styles and Canvas operations are supported, motion
uses reduced-motion behavior. The port
does not provide the upstream JIT, CLI, OS notification
service or a general-purpose shell for Terminal.
Editor and RichEditor support a subset of the original editing commands.
A visible Gallery entry does not imply a working
platform backend. The old Rust counter is compiled only in host tests.

The following files are unchanged from [longbridge/nsh v0.10.1](https://github.com/longbridge/nsh/tree/b799cb02bf7b01ffec81b2d2df6b42fee56f9b74/examples).

| Guest resource | Upstream source |
| --- | --- |
| res/App.tsx | examples/counter/App.tsx |
| res/App.test.tsx | examples/counter/App.test.tsx |
| res/Keyboard.tsx | examples/keyboard-capture/App.tsx |
| res/gallery/App.tsx and demos | examples/gallery |
| res/nsh-gallery-ui | examples/nsh-gallery-ui |

See [Gallery provenance](res/gallery/UPSTREAM.md) for omitted resources
and [Lucide licenses](res/gallery/LICENSE-LUCIDE) for icon attribution.

See [upstream sources and Rust tests](rust/UPSTREAM.md). The launcher icon
comes from [website/public/apple-touch-icon.png](https://github.com/longbridge/nsh/blob/b799cb02bf7b01ffec81b2d2df6b42fee56f9b74/website/public/apple-touch-icon.png)
in the same release, copyright 2026 Longbridge, [Apache 2.0](rust/LICENSE-APACHE).

### Standard module bundle and checks

The build uses the committed `res/standard-web.js`. See `res/LICENSE-STANDARD`
for third-party notices. To regenerate, install esbuild 0.25.11, unpack
the core-js 3.46.0 and punycode 2.3.1 npm tarballs and run
`python3 compiler/standard-web.py /path/to/nsh /path/to/core-js /path/to/punycode`
with the NSH revision pinned in `res/gallery/UPSTREAM.md`.
From the EwokOS root, run `python3 porting.qemu/test_nsh_utilities.py`
after building the X image with NSH enabled. On Apple Silicon use `--hvf`.
The guest checks known byte sequences, Unicode handling, digest and HMAC
vectors, WebCrypto view bounds, compression callbacks and entropy errors.
