# Native Shell on EwokOS

This AArch64 port opens raw TSX files in one native xserverd window.
QuickJS-NG evaluates the bundled Sucrase compiler inside EwokOS. Sucrase
strips TypeScript and transforms JSX and imports on each launch. The
EwokOS host implements a subset of [Native Shell](https://nsh.dev/),
using the upstream Rust reactive graph and Taffy 0.16.0 for layout.

## Build and run

From the repository root, put the EwokOS AArch64 cross tools
(`aarch64-none-elf-*`), Cargo and Rust on PATH. The tested environment
uses GCC 14.2.1, Rust 1.96.0 and 16 KiB guest pages. Cargo fetches the
locked dependencies on the first build. The compiler is checked in, so
only rebuilding [compiler.js](qjs/README.md) requires Node and npm.

```sh
rustup target add aarch64-unknown-none
make -C porting.qemu/kernel QEMU_MEM=1024
make -C porting.qemu/system x NSH=yes
```

Use a clean build when changing the kernel memory size. The X build puts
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
```

Both entry forms load the unmodified official Gallery TSX. The optional
demo name overrides `NSH_GALLERY_DEMO`, which defaults here to `Switch`.
Gallery may briefly show Stocks while its asynchronous selection resolves.
Allow time for the first compilation under TCG. The guest compiles the
shared UI and lazy imports on demand. Gallery uses a dedicated 4 MiB
AArch64 stack with a 2 MiB QuickJS stack budget and a 64 MiB JS heap limit.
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

From this directory, run the host checks with Node.

```sh
node tests/keyboard.js
node tests/base.js
node tests/render.js
node tests/input.js
node tests/plot.js
node tests/terminal.js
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

The single-window host implements reactive signals, computed values,
effects, conditional JSX, module loading, timers and a subset of NSH
platform APIs. The EwokOS implementation of `nsh/base` includes form
controls, menus, tabs, accordions, trees, calendar selection and paged
tables. Plot supports lines, areas, bars, rings and basic axes. Terminal
displays ANSI output and sends keys to the example's TSX program.
Scroll and List use clipped viewports. Text wraps after Taffy
assigns widths. The renderer rebuilds the tree on redraw, so signal
creation order must remain stable within each component.

This is a partial implementation. Nested text is flattened, only a
subset of Flexbox styles and Canvas operations are supported, motion
uses reduced-motion behavior and storage is process-local. The port
does not provide the upstream JIT, CLI, multiple windows, OS notification
service, GPU shaders, WebView or video playback. Standard APIs requires
Node modules such as `buffer` that are missing here. These four demos
are expected to fail the full scan. Terminal does not spawn OS processes.
Editor and RichEditor support a subset of the original editing commands.
The Storage demo can repeat its startup counter update on repaint.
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
