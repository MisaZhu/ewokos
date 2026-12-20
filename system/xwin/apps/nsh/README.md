# Native Shell on EwokOS

This AArch64 port opens raw TSX files in native xserverd windows.
QuickJS-NG evaluates the bundled Sucrase compiler inside EwokOS. Sucrase
strips TypeScript and transforms JSX and imports on each launch. The
EwokOS host implements a subset of [Native Shell](https://nsh.dev/),
using the upstream Rust reactive graph and Taffy 0.16.0 for layout.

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
python3 porting.qemu/test_nsh_gallery_all.py --interact --output /tmp/ewok-pages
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
the response defined in [actions.js](tests/actions.js). The observer
reads mounted labels, accessibility state and painted text. A label
can be below the viewport. This checks a representative action for
each demo. It does not cover every control or every backend side effect.
Without this flag the runner checks startup and rendering only.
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
