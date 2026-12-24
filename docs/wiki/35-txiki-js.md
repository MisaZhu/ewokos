# 35 txiki.js on EwokOS: Architecture, Capabilities and Application Development

> Language: **English** | [中文](35-txiki-js.zh.md)
>
> Goal: understand what txiki.js brings to EwokOS, how the static
> `/bin/tjs` runtime is layered on QuickJS-ng, libuv, libwebsockets, the
> EwokOS libc/socket/netd services and the `tjsXwin` graphics binding; how
> to build and verify it on QEMU/AArch64; and how to write an EwokOS
> graphical application in JavaScript. The tutorial uses two games as its
> working examples: the pure txiki.js **Snake** game
> (`projects/txiki/tests/snake.js`) and the native C++/widget++ **Tetris**
> app (`system/xwin/apps/tetris/tetris.cc`), including a guided port of
> the Tetris game model to txiki.js.
>
> This chapter builds on [12 Writing Your Own Apps](12-apps.md),
> [13 Graphics & Window System](13-graphics.md),
> [16 Library Ecosystem Overview](16-libs-overview.md),
> [18 Common Libraries](18-libs.md) and
> [25 Runtime Dynamic Loading](25-dlopen.md). Terminology is collected in
> the [glossary](99-glossary.md).

Every code reference below points at a real file in this repository:

| Part | File |
|---|---|
| Optional project build rules | [`projects/txiki/Makefile`](../../projects/txiki/Makefile) |
| Build guide and QEMU/Gaokun3 commands | [`docs/txiki.md`](../../docs/txiki.md) |
| Runtime capability details and limitations | [`projects/txiki/README.md`](../../projects/txiki/README.md) |
| Pinned dependency fetch (libuv, txiki.js) | [`projects/txiki/scripts/fetch_deps.sh`](../../projects/txiki/scripts/fetch_deps.sh) |
| EwokOS patches | [`projects/txiki/patches/libuv-ewokos.patch`](../../projects/txiki/patches/libuv-ewokos.patch), [`projects/txiki/patches/txiki-ewokos.patch`](../../projects/txiki/patches/txiki-ewokos.patch) |
| EwokOS ↔ POSIX compatibility layer | [`projects/txiki/compat/`](../../projects/txiki/compat/) |
| XWin binding (`globalThis.tjsXwin`) | [`projects/txiki/src/mod_xwin.c`](../../projects/txiki/src/mod_xwin.c) |
| QuickJS-ng SDK library | [`system/basic/libs/quickjs/`](../../system/basic/libs/quickjs/) |
| Upstream libwebsockets v5.1.0 port | [`system/network/libs/libwebsockets-upstream/UPSTREAM.md`](../../system/network/libs/libwebsockets-upstream/UPSTREAM.md) |
| POSIX socket layer | [`system/network/libs/socket/src/socket.c`](../../system/network/libs/socket/src/socket.c) |
| netd stack and task ABI | [`system/network/drivers/netd/stack/sock.c`](../../system/network/drivers/netd/stack/sock.c), [`system/network/drivers/netd/task.c`](../../system/network/drivers/netd/task.c) |
| Snake demo (pure txiki.js game) | [`projects/txiki/tests/snake.js`](../../projects/txiki/tests/snake.js) |
| Tetris app (native C++/widget++ game) | [`system/xwin/apps/tetris/tetris.cc`](../../system/xwin/apps/tetris/tetris.cc), [`system/xwin/apps/tetris/Makefile`](../../system/xwin/apps/tetris/Makefile) |
| Desktop app discovery | [`system/xwin/apps/xapps/xapps.cc`](../../system/xwin/apps/xapps/xapps.cc) |
| QEMU smoke test | [`porting.qemu/test_txiki.py`](../../porting.qemu/test_txiki.py) |

---

## 35.1 Why a JavaScript runtime on a microkernel

EwokOS userland programs are ordinary static ELF images built by the
cross toolchain: native desktop apps such as the file manager, terminal,
Setup, or the Tetris game are C/C++ programs linked against `libewoksys`,
`libx`, `libx++` and `libwidget++`. That model is fast and predictable,
but every new idea requires a C/C++ compile-link cycle and an
architecture-specific build.

**txiki.js** adds a second, opt-in application model: a real upstream
JavaScript runtime built into a single static `/bin/tjs` binary.

- **It is upstream txiki.js, not a home-grown interpreter.** The CLI,
  ES-module loader, `tjs` core, timers, filesystem, streams, URL,
  TCP/UDP, Workers/MessageChannel, child processes and REPL are the
  upstream implementation (pinned at `4cf1ecce`). Only the platform
  pieces (libuv, a few module patches and the EwokOS XWin binding) are
  EwokOS-specific.
- **It is engine-backed by QuickJS-ng.** The JavaScript engine is
  QuickJS-ng 0.18.0, built as the shared AArch64 SDK archive
  `libquickjs.a` with EwokOS allocator accounting and two dense-number
  array helpers.
- **It is statically linked like every other EwokOS program.** There is
  no `ld.so` and no dynamic dependency on a host JavaScript runtime:
  `/bin/tjs` contains the engine, libuv, libwebsockets, wolfSSL, the Ada
  URL parser, the txiki.js bundles and the EwokOS socket/glue code in one
  ELF image.
- **It is opt-in.** `txiki` is not in the default `projects` build list.
  The build target explicitly builds the optional
  `libwebsockets-upstream` library and then `projects/txiki`; existing
  images and app builds are unchanged unless the target is invoked.
- **The graphical SDK is still required.** Because `/bin/tjs` links the
  `tjsXwin` binding, the `x_sys` (graphics + XWin) SDK is required even
  for console-only scripts. The console smoke test above still runs in a
  text session; an X session is needed only to open a `tjsXwin` window.

Two application styles coexist on the same X desktop:

| Style | Example | How it runs | Where the logic lives |
|---|---|---|---|
| **txiki.js app** | [`projects/txiki/tests/snake.js`](../../projects/txiki/tests/snake.js) | `/bin/tjs run /bin/snake.js` (or any `.js` path) from an X terminal | JavaScript; draws into a CPU ARGB canvas through `tjsXwin` |
| **Native XWin app** | [`system/xwin/apps/tetris/tetris.cc`](../../system/xwin/apps/tetris/tetris.cc) | `/apps/tetris/tetris` from the desktop app grid (`xapps`), or an X terminal | C++ widget++/x++ `Widget` receiving native events and repainting into a `graph_t` |

The two games are therefore complementary teaching material: Snake is a
complete **txiki.js** app; Tetris is a complete **native** app whose game
model we will translate into txiki.js in §35.7. Both use the same X
server, compositor and keyboard key codes, so the port is mostly a
mapping of APIs rather than a redesign.

---

## 35.2 The stack at a glance

```
 ┌──────────────────────────── /bin/tjs (static ELF) ───────────────────────────┐
 │  JavaScript application (ES modules, tjs.*, tjsXwin, Web APIs)              │
 │  Workers / MessageChannel / SharedArrayBuffer / Atomics                     │
 ├─────────────────────────────────────────────────────────────────────────────┤
 │  upstream txiki.js core  (4cf1ecce + EwokOS patches)                        │
 │  CLI · VM · modules · timers · streams · fs · process · worker · URL(Ada)   │
 │  fetch / WebSocket / tjs.serve  (upstream lws modules)                      │
 ├───────────────┬───────────────────────────┬─────────────────────────────────┤
 │ QuickJS-ng    │ libuv dd9f081c            │ libwebsockets v5.1.0 + wolfSSL  │
 │ 0.18.0        │ + libuv-ewokos.patch      │ (libwebsockets-upstream.a)      │
 │ libquickjs.a  │ + compat/ glue/stubs      │ + custom lws event lib on libuv │
 ├───────────────┴───────────────────────────┴─────────────────────────────────┤
 │ EwokOS libc + POSIX socket layer + netd + vfsd + XWin/xserverd              │
 └─────────────────────────────────────────────────────────────────────────────┘
```

### Components and responsibilities

| Component | Version / source | Path | Role |
|---|---|---|---|
| **QuickJS-ng** | 0.18.0 (`d7215b0a`), QuickJS core, regexp, unicode, dtoa | [`system/basic/libs/quickjs/`](../../system/basic/libs/quickjs/) | JavaScript engine; installed as `include/quickjs.h` and `lib/libquickjs.a` for the AArch64 SDK |
| **libuv** | `dd9f081c` (txiki.js pin) + EwokOS platform patch | [`projects/txiki/patches/libuv-ewokos.patch`](../../projects/txiki/patches/libuv-ewokos.patch), [`projects/txiki/compat/`](../../projects/txiki/compat/) | Event loop, timers, poll, streams, filesystem, threads, child processes |
| **txiki.js core** | `4cf1ecce` + EwokOS patches | [`projects/txiki/Makefile`](../../projects/txiki/Makefile), [`projects/txiki/patches/txiki-ewokos.patch`](../../projects/txiki/patches/txiki-ewokos.patch) | CLI/REPL, module loader, `tjs` APIs, workers, modules, miniz, embedded CA bundle |
| **Ada URL parser** | bundled in txiki.js `deps/ada` | built in `projects/txiki/Makefile` | WHATWG `URL`/`URLSearchParams`; the only C++ in `/bin/tjs`, built C++20 with `-fno-exceptions -fno-rtti` |
| **libwebsockets** | upstream v5.1.0 (`5f39aa48`) | [`system/network/libs/libwebsockets-upstream/`](../../system/network/libs/libwebsockets-upstream/) | HTTP/1.1, HTTP/2 (compiled, untested), WebSocket client/server, TLS via wolfSSL, SOCKS5, Netscape cookie jar |
| **lws ↔ libuv event lib** | txiki.js `lws-evlib.c` / `lws-utils.c` modules | compiled from `projects/txiki/third_party/txiki.js` | Drives upstream lws from the existing libuv loop; no second event thread |
| **wolfSSL** | EwokOS SDK wolfSSL with `WOLFSSL_USER_IO` callbacks and `WOLFSSL_SHA224` enabled | [`system/network/libs/wolfssl/`](../../system/network/libs/wolfssl/) | TLS (`https:`, `wss:`) and `tjs:hashing` digests |
| **EwokOS socket layer** | POSIX-shaped headers + `netd` stack | [`system/network/libs/socket/`](../../system/network/libs/socket/), [`system/network/drivers/netd/`](../../system/network/drivers/netd/) | IPv4 stream/datagram sockets used by libuv and `tjs:posix-socket` |
| **EwokOS libc/VFS fixes** | small, focused patches | [`system/basic/libc/libewoksys/`](../../system/basic/libc/libewoksys/), [`system/basic/sys/vfsd/handlers.c`](../../system/basic/sys/vfsd/handlers.c) | POSIX semantics libuv/lws depend on (see §35.2.3) |
| **`tjsXwin` binding** | `mod_xwin.c` (334 lines) | [`projects/txiki/src/mod_xwin.c`](../../projects/txiki/src/mod_xwin.c) | One X window + CPU ARGB canvas + key queue; the only EwokOS-specific JS graphics API |

### 35.2.1 QuickJS-ng as a reusable SDK library

The engine is deliberately a **separate SDK library**, not linked only
inside txiki:

- `system/basic/libs/quickjs/Makefile` compiles `quickjs.c`,
  `libregexp.c`, `libunicode.c` and `dtoa.c` into `libquickjs.a` and
  installs `quickjs.h`. It is enabled for `ARCH=aarch64` in
  [`system/basic/libs/Makefile`](../../system/basic/libs/Makefile).
- Because EwokOS libc lacks `malloc_usable_size`, the EwokOS allocator in
  `quickjs.c` keeps requested allocation sizes in an eight-byte prefix so
  the GC and `JS_SetMemoryLimit()` can account for heap use accurately.
  `tests/host.c` asserts the heap limit restores its budget after a free.
- The EwokOS extensions `JS_CopyNumberArray()` and
  `JS_CompareNumberArray()` provide fast paths for dense numeric arrays
  and return a fallback result for sparse arrays, non-number elements,
  length mismatches or proxies. The same host test asserts both the fast
  path and the fallback behavior.
- Build consumers and any cached bytecode against the same engine
  revision.

QuickJS-ng is also the reason the runtime is small enough for a
microkernel userland: there is no baseline JIT and no hidden host
dependency.

### 35.2.2 libuv and the compatibility layer

`libuv-ewokos.patch` teaches libuv about `__ewokos__`: the Unix backend
is selected, a `child_reaper` timer polls `waitpid(WNOHANG)` because
EwokOS has no `SIGCHLD`, process spawning uses ordinary `pipe()` instead
of `socketpair()`, and a few platform checks are adjusted.

The `compat/` directory fills in the rest of the POSIX surface:

| File | Purpose |
|---|---|
| [`compat/uv_ewokos_compat.h`](../../projects/txiki/compat/uv_ewokos_compat.h) | Missing POSIX declarations, EwokOS errno sign handling for libuv's `#if EDOM > 0` tests, thread/cond helpers |
| [`compat/uv_ewokos_glue.c`](../../projects/txiki/compat/uv_ewokos_glue.c) | `uv_exepath()` (from `procinfo.cmd`, path lookup, canonical fallback), `uv__random_ewokos()` (SplitMix64 over clock/pid/addresses/atomic counter), memory/CPU/uptime queries |
| [`compat/uv_ewokos_stubs.c`](../../projects/txiki/compat/uv_ewokos_stubs.c) | Small C++ runtime pieces needed by the Ada parser's libstdc++ objects (`__cxa_atexit`, `__dso_handle`, `__xpg_strerror_r`, `_impure_ptr`) and libc/pthread shims |
| [`compat/txiki_ewokos_config.h`](../../projects/txiki/compat/txiki_ewokos_config.h) | Sets `TJS__PLATFORM="ewokos"` |
| [`compat/include/`](../../projects/txiki/compat/include/) | `spawn.h` (no-op `posix_spawn*`, forced off on EwokOS), `ifaddrs.h`, `sys/statfs.h`, `mbedtls/*` placeholders |

`uv__random_ewokos()` is explicitly **not a CSPRNG**: it exists so
libuv's random tests and non-cryptographic use work. Cryptographic
randomness/TLS entropy is a known limitation of EwokOS until a real
entropy device exists; wolfSSL/lws use their own RNG path for TLS.

### 35.2.3 EwokOS libc, VFS and network changes required by txiki.js

Making a POSIX-shaped runtime work on a microkernel also required a
compact set of fixes outside `projects/txiki`:

| Area | Change | Source |
|---|---|---|
| Process exec | `proc_exec_with_cmdline()` sets `errno` (`EINVAL`/`ENOENT`/`ENOMEM`/`EIO`) and returns `-1` with `ENOEXEC` if the image did not load instead of pretending success; libuv relies on this to fail `uv_spawn` cleanly | [`system/basic/libc/libewoksys/ewoksys/src/proc.c`](../../system/basic/libc/libewoksys/ewoksys/src/proc.c) |
| `poll()` timing and multi-fd waits | `vfs_poll()` measures finite timeouts with the fine clock (`kernel_tic_nsec`), bounds multi-fd waits by a growing slice/backoff, and rechecks shared-memory pipes so libuv's event loop makes progress when vfsd keeps only one waiter per pid | [`system/basic/libc/libewoksys/ewoksys/src/vfs.c`](../../system/basic/libc/libewoksys/ewoksys/src/vfs.c) |
| Condition variables | `pthread_condattr_setclock(CLOCK_MONOTONIC)` is honored; the unused `signaled` slot holds the `clock_id`; timed waits compute the remaining interval with the requested clock; `nanosleep()` accepts `req == rem` | [`pthread.h`](../../system/basic/libc/libewoksys/include/pthread.h), [`pthread_cond.c`](../../system/basic/libc/libewoksys/src/pthread/pthread_cond.c), [`nanosleep.c`](../../system/basic/libc/libewoksys/src/time/nanosleep.c) |
| Signals | `kill()` reports `ESRCH` and `signal()` reports `EINVAL` instead of returning raw negative kernel results; `NSIG` bounds are checked | [`kill.c`](../../system/basic/libc/libewoksys/src/signal/kill.c), [`signal.c`](../../system/basic/libc/libewoksys/src/signal/signal.c) |
| Descriptors and files | `dup3()` validates flags and applies `O_CLOEXEC`; `pipe2()` honors `O_NONBLOCK`/`O_CLOEXEC` and clears flags not requested; `ftruncate()` preserves the current offset and checks write access; `realpath()` canonicalizes relative paths against cwd and handles `..`/`.` | [`dup3.c`](../../system/basic/libc/libewoksys/src/unistd/dup3.c), [`ftruncate.c`](../../system/basic/libc/libewoksys/src/unistd/ftruncate.c), [`realpath.c`](../../system/basic/libc/libewoksys/src/stdlib/realpath.c) |
| VFS permissions | Opening a file without access returns `EACCES` rather than `EPERM` | [`system/basic/sys/vfsd/handlers.c`](../../system/basic/sys/vfsd/handlers.c) |
| Socket headers | POSIX `AF_LOCAL`/`PF_UNIX`/`PF_*` aliases, `SO_TYPE`, `SO_REUSEPORT`, `SO_KEEPALIVE`, `SO_BROADCAST`, `SO_LINGER`, `SO_RCVBUF`, `SO_SNDBUF`, TCP keepalive options, `cmsghdr`/`CMSG_*` macros, `SOCK_NONBLOCK`/`SOCK_CLOEXEC`/`SOCK_TYPE_MASK`, `in6addr_any`, `sys/uio.h` include and `sys/un.h` | [`system/network/libs/socket/include/`](../../system/network/libs/socket/include/) |
| Socket runtime | `socket()` validates `AF_INET`/type/protocol and applies `SOCK_NONBLOCK`/`SOCK_CLOEXEC`; `getsockname()`/`getpeername()` exist; `sendmsg()`/`recvmsg()` gather/scatter via the existing paths; POSIX error mapping (`sock_fail`), non-blocking `EAGAIN`/`EINPROGRESS`, option acceptance, `SO_REUSE*` | [`system/network/libs/socket/src/socket.c`](../../system/network/libs/socket/src/socket.c) |
| netd stack | `SOCK_GETNAME`/`SOCK_GETPEER` commands, reuse-option state, UDP connected/receive semantics, batch receive ABI preserved, task-side response shaping | [`system/network/drivers/netd/stack/`](../../system/network/drivers/netd/stack/), [`task.c`](../../system/network/drivers/netd/task.c) |
| lws build prerequisites | `sys/un.h`, `sys/uio.h`, POSIX socket constants, `WOLFSSL_SHA224` | [`system/network/libs/socket/include/`](../../system/network/libs/socket/include/), [`wolfssl/include/user_settings.h`](../../system/network/libs/wolfssl/include/user_settings.h) |

Note that this branch's socket runtime is **IPv4-only**: `socket()`
rejects other domains with `EAFNOSUPPORT` (IPv6 is not implemented;
`AF_UNIX` constants/`sockaddr_un` are available for source compatibility,
but there is no Unix-domain transport). `socketpair(SOCK_STREAM)` is
emulated over a loopback TCP connection in the socket library.

### 35.2.4 Upstream libwebsockets on the libuv loop

`system/network/libs/libwebsockets-upstream` is a separate, opt-in port
of the real upstream libwebsockets v5.1.0 (commit `5f39aa48`), distinct
from the minimal `system/network/libs/libwebsockets` used by `ws_test`.
`UPSTREAM.md` records the exact configuration and the small EwokOS
patches:

- wolfSSL backend with `WOLFSSL_USER_IO` callbacks for client/server
  TLS; hostname verification uses `wolfSSL_check_ip_address()` for
  numeric hosts and `wolfSSL_check_domain_name()` otherwise;
- `lws_plat_get_random()` routes to `lws_ewokos_get_random()` because
  EwokOS has no `/dev/urandom`;
- cookie-jar rename works around the EwokOS VFS rename semantics;
- the SHA-1 port uses wolfSSL because the upstream built-in SHA-1
  produced wrong digests on EwokOS;
- wolfSSL file APIs are implemented with buffer APIs because the
  EwokOS wolfSSL is built with `NO_FILESYSTEM`;
- HTTP/1.1 and WebSocket are exercised; HTTP/2 is compiled in but not yet
  exercised by a test server; HTTP/3 is disabled (no QUIC method in the
  EwokOS wolfSSL).

txiki.js adds its own lws event backend (`lws-evlib.c`) through lws's
public `event_lib_custom` API so lws sockets, timers and wsi timeouts
are driven by the **existing libuv loop** — `/bin/tjs` does not start a
second lws event thread. `lws-utils.c` and upstream
`httpclient.c`/`httpserver.c`/`ws.c` implement `fetch`, `WebSocket` and
`tjs.serve`.

### 35.2.5 The `tjsXwin` graphics binding

`mod_xwin.c` is the bridge between JavaScript and the EwokOS native X
window stack. It owns exactly **one** window and **one** CPU ARGB canvas
(`uint32_t`, `0xAARRGGBB`) per main-thread runtime. It is initialized
only when the runtime is not a worker; `globalThis.tjsXwin` is therefore
absent inside Workers by design.

| API | Behavior |
|---|---|
| `tjsXwin.open(width, height, title)` | Validates `64 ≤ width,height ≤ 4096`, tears down any previous window, allocates a zeroed `width × height` ARGB canvas, creates an `xwin` at `(64, 48)` with `XWIN_STYLE_NORMAL \| XWIN_STYLE_NO_RESIZE`, enables XIM input routing (`xwin_call_xim(true)`), makes it visible and installs repaint/event/close callbacks. Throws if the window cannot be opened. |
| `tjsXwin.clear(argb)` | Fills the entire canvas with `argb` (default opaque black). |
| `tjsXwin.fillRect(x, y, w, h, argb)` | Clipped rectangle fill; default color white; negative coordinates and out-of-bounds spans are clipped. |
| `tjsXwin.pixel(x, y, argb)` | Sets one canvas pixel if in bounds. |
| `tjsXwin.present()` | Calls `xwin_repaint()` on the native window. The native repaint callback then copies the canvas into the window's `graph_t` (limited to `min(window, canvas)` dimensions). |
| `tjsXwin.poll()` | Pumps pending X events (`x_poll_event` → `xwin_dispatch_event`), retries pending presents, and returns the next queued key code, `-1` when the queue is empty, or `-2` after the window has been closed. |
| `tjsXwin.focus()` | Requests keyboard focus with `XWIN_CNTL_TRY_FOCUS`. Clicking the window also requests focus in the native mouse handler. |
| `tjsXwin.close()` | Closes and destroys the window, frees the canvas and resets state. |
| `tjsXwin.size()` | Returns `{ width, height }` of the current canvas. |

Important properties for app authors:

- **No separate UI thread.** The binding uses no `x_run()` thread; a
  JavaScript timer calls `poll()` regularly, so the libuv event loop
  remains in charge of timers, files, network and workers. This is the
  same idea as xterm's `callXIM(true)` routing, adapted to JS.
- **Input queue.** Up to 64 key codes are buffered; when full the newest
  key is dropped. `Esc` is handled by the native event callback: it marks
  the window closed and closes it, so the next `poll()` returns `-2` once
  the queue drains.
- **Event-driven presentation.** JS drawing only mutates the CPU canvas;
  `present()` requests a repaint, and the native `on_repaint` callback
  copies the canvas into the window graph for xserverd to composite.
- **Main-thread only.** Workers cannot call `tjsXwin`; keep rendering in
  the main runtime and use Workers for game AI, compression, networking
  or compute.

---

## 35.3 Runtime model: lifecycles and data paths

### 35.3.1 Process and event loop

```
/bin/tjs run app.js
  └─ CLI loads the script as an ES module and evaluates it in QuickJS-ng
       ├─ setTimeout/setInterval/await Promise  ──▶ libuv timer callbacks
       ├─ await tjs.readFile()/writeFile()      ──▶ libuv fs + threadpool
       ├─ fetch()/WebSocket/tjs.serve()         ──▶ lws modules ─▶ lws-evlib ─▶ libuv poll
       │                                              └─▶ wolfSSL ─▶ EwokOS socket ─▶ netd
       └─ tjsXwin.open()                        ──▶ xwin_open ─▶ xserverd window
```

- The main JS runtime stack is capped at **384 KiB**, matching the
  EwokOS 512 KiB main-thread stack. This is enforced by the
  `txiki-ewokos.patch`; runaway recursion fails as a JavaScript exception
  instead of crashing the C stack.
- A `Worker` runs on a real pthread (kernel stack 1 MiB) and also uses a
  384 KiB JS stack. Messages use the upstream in-process `MessageChannel`
  / structured-clone implementation over `uv_async`; 128 KiB payloads,
  `SharedArrayBuffer`, `Atomics` and `MessagePort` are supported.
- `tjs.spawn()` goes through libuv's `fork()`/`execve()` path with
  ordinary pipes for stdio; since EwokOS has no `SIGCHLD`, libuv reaps
  children with a 20 ms internal `uv_timer_t` calling
  `waitpid(WNOHANG)`. EwokOS reports wait status `0` for every child, so
  `exit_status` is always `0` and `term_signal` is `null`; lifecycle
  completion is still reliable.
- `tjs.exec()` replaces the process image (`execvp`) and does not return
  on success.
- `uv_signal` / `tjs.addSignalListener()` return `ENOSYS` because EwokOS
  has no `sigaction` delivery into a libuv self-pipe; `subprocess.kill()`
  works through the EwokOS signal syscall.
- `tjs.watch()` reports `ENOSYS` (`uv_fs_event` is unimplemented).

### 35.3.2 A frame of Snake through the whole stack

This diagram is the mental model for every `tjsXwin` game:

```
 every 33 ms (setInterval on libuv):
   tjsXwin.poll()
      ├─ x_poll_event()  ─── reads pending X events
      ├─ xwin_dispatch_event() ── key events pushed to the 64-entry JS key queue
      └─ returns next key code (-1 none, -2 closed)
   JS game logic (Snake/Tetris state, collision, scoring)
   JS drawing: tjsXwin.clear/fillRect/pixel ── writes the CPU ARGB canvas
   tjsXwin.present()
      └─ xwin_repaint() ──▶ xserverd works out dirty rects
           └─ native on_repaint callback memcpy(canvas → window graph)
                └─ xserverd composites to the framebuffer
```

The native repaint callback runs in the txiki.js process when the X
server asks for a repaint; it is a plain `memcpy` row by row, so
`present()` costs only the canvas copy plus the X repaint request. Games
therefore choose a small canvas (Snake is 560×440) and redraw only on
state changes or fixed ticks.

---

## 35.4 Capabilities and limits

### 35.4.1 What works today

| Area | Surface | Implementation |
|---|---|---|
| **Engine** | Modern ECMAScript, ES modules, `import.meta.url`, 384 KiB stack, memory limits | `system/basic/libs/quickjs/` (`libquickjs.a`, `quickjs.h`) |
| **CLI / lifecycle** | `/bin/tjs --version`, `tjs eval "…"`, `tjs run FILE`, REPL, `tjs.version`, `tjs.cwd`, `tjs.exit()` | upstream txiki.js CLI + bundled `run-main`/`run-repl` |
| **Async core** | `setTimeout`, `setInterval`, `clearTimeout`, Promises/async-await, `AbortController` | libuv + bundled core JS |
| **Filesystem & streams** | `tjs.readFile` / `tjs.writeFile` (async), upstream fs APIs, `TextEncoder`/`TextDecoder`, `CompressionStream`/`DecompressionStream` for `gzip`, `deflate`, `deflate-raw` | `mod_fs.c`, `miniz.c` (`txiki-ewokos.patch` adds raw-deflate detection) |
| **URL** | `URL`, `URLSearchParams` | Ada parser (`deps/ada`) |
| **Hashing** | `import { createHash } from 'tjs:hashing'`: md5, sha1, sha224, sha256, sha384, sha512, sha512_224/256, sha3_* | wolfSSL (`src/txiki_hashing.c`) |
| **TCP / UDP / raw POSIX sockets** | `tjs.listen('tcp', …)`, `tjs.connect('tcp'\|'udp', …)`, `tjs:posix-socket` `PosixSocket` with UDP `sendmsg`/`recvmsg`, TCP listen/accept, `uv_poll` | libuv + EwokOS `libsocket`/netd + `mod_posix-socket.c` |
| **HTTP / HTTPS** | Global `fetch` with streaming request bodies, redirects, cookies (`$TJS_HOME/cookies.txt`), gzip/deflate decoding, `AbortController`, HTTP(S) proxy/SOCKS5 via lws | upstream `httpclient.c`, `lws-evlib.c`, libwebsockets-upstream + wolfSSL |
| **WebSocket** | Global `WebSocket` (`ws://`, `wss://`), text/binary/close handshake; certificate verification via CA bundle or `--tls-ca FILE` / `TJS_CA_BUNDLE` / `SSL_CERT_FILE`, `fetch(..., { allowInsecure: true })` | upstream `ws.c`, lws + wolfSSL |
| **HTTP/WS server** | `tjs.serve({ port, listenIp, fetch, websocket })` with HTTP GET/POST/404 and `ctx.server.upgrade(req)` WebSocket upgrade | upstream `httpserver.c` + lws |
| **Concurrency** | `Worker`, `MessageChannel`, structured clone, 128 KiB payloads, `SharedArrayBuffer` + `Atomics` | pthread + `uv_async` |
| **Processes** | `tjs.spawn()` with piped stdout/stderr; `tjs.exec()` image replacement | libuv process + EwokOS `proc_exec` fixes |
| **Graphics** | `globalThis.tjsXwin` — one X window, 32-bit ARGB canvas, clipped rectangle fills, pixel, key queue, `present`, `focus`, `size`, `close` | `projects/txiki/src/mod_xwin.c` |

Optional tests and their sources are listed in
[`projects/txiki/README.md`](../../projects/txiki/README.md): `hello.js`,
`worker-main.js`/`worker-sab.js`, `process.js`, `net-tcp.js`,
`http-fetch.js`, `ws-echo.js`, `serve.js`, `compression.js`,
`hashing.js`, `posix-socket.js`, `snake.js`, the TLS fixtures and the
selected upstream libuv test runner (`uv_tests`).

### 35.4.2 Known limits and honest gaps

| Limit | Effect in practice |
|---|---|
| **IPv4-only socket stack** | `socket(AF_INET6, …)` / `AF_UNIX` return `EAFNOSUPPORT`; there are no Unix-domain sockets or control messages. `socketpair(SOCK_STREAM)` is emulated over loopback TCP. |
| **No dynamic loading / no FFI / no WASM / no SQLite** | Only the modules compiled into `/bin/tjs` are available; adding a native module means adding source to `projects/txiki` or extending `mod_xwin.c`. |
| **`tjs.connect('tls')` is a stub** | Generic TLS sockets are not available; use `https://`/`wss://` via lws instead. |
| **WebCrypto (`crypto.subtle`) is a stub** | Startup constants exist for the polyfill, but calls throw “not available”; use `tjs:hashing` for hashing. |
| **`tjs.watch()` / `uv_signal` return `ENOSYS`** | File watching and JS signal listeners are unavailable; polling or child-process kill are the alternatives. |
| **Child exit status is always 0** | `subprocess.wait()` reports `exit_status: 0` / `term_signal: null`; check child output yourself if you need to know failure. |
| **Non-CSPRNG `uv__random_ewokos()`** | Non-crypto random only; crypto/TLS entropy needs a real entropy source (see the note in §35.2.2). |
| **Networking protocol limits** | HTTP/2 is compiled but untested; HTTP/3/QUIC disabled; wolfSSL is built single-threaded and serialized by a mutex, so concurrent TLS works but does not parallelize crypto; external HTTPS/WSS was not tested on the Gaokun3 factory retest. |
| **Main-thread single window** | `tjsXwin` owns one window and one canvas on the main JS thread; no native widget toolkit, fonts, menus or dialogs from JS. Use native C++/widget++ when you need full desktop widgets. |
| **Stack and frame tests** | Main/worker JS stack 384 KiB; EwokOS's 512 KiB main stack and pthread limits keep the runtime bounded; deep recursion raises `RangeError`. |

---

## 35.5 Build, install and test

Use the EwokOS AArch64 cross toolchain on `PATH`. The optional project
fetches its two pinned upstream checkouts into the ignored
`projects/txiki/third_party/` directory and applies the EwokOS patches:

```sh
git submodule update --init --recursive
make -C projects/txiki fetch
```

### AArch64 virt

```sh
make -C porting.qemu/kernel ARCH=aarch64 PAGE_SIZE=16k QEMU_MEM=1024
make -C porting.qemu/system ARCH=aarch64 x_sys
make -C projects/txiki ARCH=aarch64 HW=virt js-tests-install uv-tests-install snake-install
make -C porting.qemu/system ARCH=aarch64 projs txiki
python3 porting.qemu/test_txiki.py --workers --process --loopback
```

- `x_sys` builds the graphical SDK (QuickJS-ng is built as part of the
  AArch64 basic libraries, and the XWin libraries are installed).
- `make -C projects/txiki … js-tests-install snake-install` stages the JS
  tests under `/home/root` and the Snake demo at `/bin/snake.js`;
  `uv-tests-install` is optional.
- `projs txiki` runs the top-level `projects/txiki` target, which builds
  `libwebsockets-upstream` and `/bin/tjs`, then stages the final rootfs.
- The smoke test copies a disposable console subset from
  `porting.qemu/system/build_aarch64` into a temporary ext3 image and
  boots QEMU with `virt`/TCG. It verifies the CLI version, relative and
  absolute script paths, `import.meta.url`, timers and file I/O in
  `/tmp`; `--workers` adds Worker/SharedArrayBuffer/MessageChannel,
  `--process` adds child spawn and missing-binary failure, and
  `--loopback` adds a TCP round trip through the guest's `netd` on an
  isolated hubport with no host/LAN network.

Expected success marker: `txiki.js smoke test PASS`.

### Gaokun3

```sh
make -C hardwares/qcom/8gen3/system ewokos="$PWD" GAOKUN3=1 x_sys
make -C projects/txiki ARCH=aarch64 HW=8gen3 snake-install
make -C hardwares/qcom/8gen3/system ewokos="$PWD" GAOKUN3=1 projs txiki
```

On the Gaokun3 factory image retest recorded in
[`docs/txiki.md`](../../docs/txiki.md), `/bin/tjs --version` reported
`v26.11.0` with QuickJS-ng 0.18.0; timer/file round trips with relative
and parent paths, Worker/MessageChannel/SAB/Atomics, child processes,
compression, and loopback TCP/UDP/poll/HTTP fetch/WebSocket passed. Use
the board's normal packaging/flashing flow to install the staged
rootfs.

### Host-side unit tests

Two small test scripts run without an OS boot:

```sh
sh system/basic/libs/quickjs/tests/run-host.sh
sh system/basic/libc/libewoksys/tests/run_realpath.sh
```

The QuickJS host test checks `JS_CopyNumberArray`,
`JS_CompareNumberArray` and the EwokOS heap-limit accounting; the
realpath host test compiles the libc implementation against a stand-in
VFS with ASan/UBSan.

### Running inside the QEMU guest

From the guest console (`login:` → shell):

```text
/bin/tjs --version
/bin/tjs eval "console.log('hi')"
/bin/tjs run /home/root/hello.js
/bin/tjs run /home/root/worker-main.js
/bin/tjs run /home/root/net-tcp.js
```

For graphical apps, start an X session (the `misa` desktop from
`x_sys`) and run `/bin/tjs run /bin/snake.js` from its terminal; for the
native Tetris app, launch `Tetris` from the app grid or run
`/apps/tetris/tetris` from an X terminal.

---

## 35.6 Tutorial 1: Snake — a complete txiki.js application

[`projects/txiki/tests/snake.js`](../../projects/txiki/tests/snake.js)
is 329 lines of plain JavaScript with no native module of its own beyond
`tjsXwin`. It demonstrates the whole `tjsXwin` application loop: window,
canvas, input queue, fixed-rate game clock, rendering and game state.

### Controls and installation

```sh
make -C projects/txiki ARCH=aarch64 HW=virt snake-install
```

Then in an X session:

```text
/bin/tjs run /bin/snake.js
```

- Arrow keys steer; the first arrow starts the game.
- `P` pauses/resumes.
- `Enter` or `Space` restarts after game over.
- `Esc` or the window close button quits.
- Click the game window (or Alt-Tab) if keyboard focus is still on the
  xterm; `tjsXwin.open()` also requests focus and retries focus after
  300 ms.

### 35.6.1 Constants and board geometry

```js
const COLS = 28, ROWS = 20, CELL = 20, HUD_H = 40;
const WIDTH = COLS * CELL;              // 560
const HEIGHT = ROWS * CELL + HUD_H;     // 440
const COLOR_BG = 0xff0b1310;            // 0xAARRGGBB
```

Snake draws a 5×7 bitmap font itself: each glyph is five column bytes
(bit 0 = top row), and `drawText()` expands bits into `fillRect` calls.
The canvas owns every pixel, so there is no font or text API to link.
The same helper can display scores, level, HOLD/NEXT labels, etc. in the
Tetris port (§35.7).

### 35.6.2 Opening the window and the event pump

```js
const xwin = globalThis.tjsXwin;
xwin.open(WIDTH, HEIGHT, 'Snake - txiki.js');
xwin.focus();
setTimeout(() => xwin.focus(), 300);   // catch focus after mapping
```

The main loop is a 33 ms `setInterval` on the libuv loop. On every tick
it drains the key queue first, then advances the game by fixed
`tickMs` steps:

```js
setInterval(() => {
    for (;;) {
        const key = xwin.poll();
        if (key === -1) break;          // queue empty
        if (key === -2) tjs.exit(0);    // window closed
        handleKey(key);
    }

    const now = Date.now();
    if (gameOver || paused || !started) {
        last = now;
        return;
    }
    acc += now - last;
    last = now;

    let moved = false;
    while (acc >= tickMs && !gameOver) {
        acc -= tickMs;
        step();
        moved = true;
    }
    if (moved) draw();
}, 33);
```

Why an accumulator instead of moving on every timer tick? `setInterval`
is a presentation tick (about 30 Hz), while `tickMs` is the game rule
speed (starts at 140 ms and decreases to 70 ms as the score rises). The
accumulator keeps movement speed independent of timer jitter, and the
`last = now` reset when paused/game-over prevents a burst of catch-up
steps after resuming.

Key codes are the numeric values from
[`ewoksys/keydef.h`](../../system/basic/libc/libewoksys/ewoksys/include/ewoksys/keydef.h):
`KEY_RIGHT=4`, `KEY_UP=5`, `KEY_LEFT=19`, `KEY_DOWN=24`,
`KEY_ENTER=13`, `KEY_SPACE=32`, and character keys such as `'p' = 112`
arrive as their ASCII value. `handleKey()` ignores a direct reversal
(`d.x === -dir.x && d.y === -dir.y`), buffers the next direction in
`nextDir`, and applies it in `step()`, so multiple keys between two
ticks cannot turn the snake around into itself.

### 35.6.3 Game state and rules

The state is a few plain variables: `snake` (array of `{x,y}` cells,
head first), `dir`/`nextDir`, `food`, `score`, `best`, `gameOver`,
`paused`, `started`, `tickMs`, `acc`, `last`.

- `reset()` places a four-cell snake in the centre moving right, clears
  the score and places food.
- `placeFood()` tries 2000 random free cells and then scans
  deterministically when the board is nearly full; returning no cell
  ends the game.
- `step()` moves the head, checks wall/self collision, eats food
  (`+10` points, spawns new food, speeds up every 50 points:
  `tickMs = Math.max(70, 140 - Math.floor(score / 50) * 10)`), otherwise
  pops the tail.
- `endGame()` sets `gameOver` and updates the in-memory best score.

### 35.6.4 Drawing and presenting

Every redraw:

1. `xwin.clear(COLOR_BG)` clears the whole canvas;
2. draws the board background, grid lines and wall frame;
3. draws the HUD (`SCORE`, `SNAKE`) with the bitmap font;
4. draws food (two nested squares) and the snake tail-to-head with
   `drawCell()` insets;
5. draws the GAME OVER / PRESS ARROW / PAUSED overlay;
6. calls `xwin.present()` once at the end.

`present()` must be called exactly when the canvas is complete, because
the native `on_repaint` callback copies the canvas into the window graph
synchronously when xserverd asks for a repaint. Drawing before the first
`present()` is free; drawing without `present()` leaves the window blank.

### 35.6.5 Reusable `tjsXwin` app skeleton

The smallest event-loop skeleton for any EwokOS JavaScript game is:

```js
const xwin = globalThis.tjsXwin;
if (!xwin) throw new Error('tjsXwin is not available in this build');

xwin.open(320, 240, 'My EwokOS app');
xwin.focus();
setTimeout(() => xwin.focus(), 300);

setInterval(() => {
    for (;;) {
        const key = xwin.poll();
        if (key === -1) break;
        if (key === -2) tjs.exit(0);
        onKey(key);
    }
    update();
    render();          // xwin.clear/fillRect/pixel...
    xwin.present();
}, 33);
```

Useful extensions while learning:

- **High score persistence**: use asynchronous
  `await tjs.writeFile('/home/root/snake.best', String(best))` and
  `new TextDecoder().decode(await tjs.readFile(...))`.
- **AI pathfinding**: compute the path for a second snake or an
  auto-pilot in a `Worker`; workers cannot touch `tjsXwin`, so send the
  chosen direction back with `postMessage`.
- **Network play**: `tjs.listen('tcp', ...)` / `tjs.connect('tcp', ...)`
  with `Uint8Array` streams works on loopback and netd; see
  `tests/net-tcp.js`.
- **Pitfalls**: forgetting `present()` (blank window), calling
  `tjsXwin` from a Worker (undefined), blocking the main loop with a
  synchronous loop (input and repaint stop), or assuming keyboard focus
  without clicking the window.

---

## 35.7 Tutorial 2: Tetris — native reference and txiki.js port

The repository's Tetris is a **native C++/widget++ app**,
[`system/xwin/apps/tetris/tetris.cc`](../../system/xwin/apps/tetris/tetris.cc)
(794 lines), built by `x_sys` and installed under `/apps/tetris` with
its launcher icon. It is an excellent second tutorial because:

1. it shows the native `x++`/`widget++` application model in action
   (`WidgetWin`, `RootWidget`, `Widget`, `widgetXRun`); and
2. its complete game model is a blueprint that can be ported to
   txiki.js on top of `tjsXwin`, reusing Snake's canvas and event-loop
   patterns.

### 35.7.1 Build, install and launch

`system/xwin/apps/Makefile` lists `tetris` in `DIRS`, so the normal
graphical build compiles it:

```sh
make -C porting.qemu/system ARCH=aarch64 x_sys
```

The app Makefile copies `res/` (including `res/icon.png`) into
`rootfs/apps/tetris` and links `/apps/tetris/tetris` with
`$(EWOK_LIB_X) $(EWOK_LIB_GRAPH) $(EWOK_LIBC) -lcxx` after compiling
`tetris.cc` with the EwokOS C++ toolchain. The desktop launcher
(`xapps`, [`system/xwin/apps/xapps/xapps.cc`](../../system/xwin/apps/xapps/xapps.cc))
scans `/apps`: a directory containing an executable named after the
directory (`/apps/tetris/tetris`) is shown as an app, using its
`res/icon.png` (or a theme override) as the icon. Launch it from the app
grid or run `/apps/tetris/tetris` from an X terminal.

Controls: `Left`/`Right` move, `Down` soft drop, `Up`/`X` rotate
clockwise, `Z` rotate counter-clockwise, `Space` hard drop, `C` hold/swap,
`P` pause, `R` restart. Clicking the window focuses it and enables XIM
input.

### 35.7.2 Native architecture walkthrough

```cpp
X x;
WidgetWin win;
RootWidget* root = new RootWidget();
win.setRoot(root);
root->setType(Container::VERTICAL);
root->setAlpha(false);
TetrisWidget* game = new TetrisWidget();
root->add(game);
root->focus(game);
win.open(&x, -1, -1, -1, 420, 640, "Tetris",
         XWIN_STYLE_NORMAL | XWIN_STYLE_NO_BG_EFFECT);
win.callXIM(true);
win.setTimer(30);
widgetXRun(&x, &win);
```

- `TetrisWidget` derives from `Widget` and overrides three callbacks:
  `onRepaint(graph_t*, XTheme*, const grect_t&)`, `onIM(xevent_t*)` and
  `onTimer(timerFPS, timerSteps)`. `widgetXRun()` drives the event loop;
  `win.setTimer(30)` asks for a 30 FPS timer callback; `callXIM(true)`
  routes keyboard input through the input-method proxy.
- **State** in the class: `board_[20][10]`, rotation masks
  `masks_[7][4]`, current `curType_`/`curRot_`/`px_`/`py_`, next queue
  `nextQ_[3]`, `holdType_`/`holdUsed_`, `score_`/`lines_`/`level_`,
  `paused_`/`gameOver_`/`grounded_`, `lastGravity_`/`lockStart_`/
  `lockResets_`, and the 7-bag `bag_`/`bagIdx_`.
- **Pieces**: `kCols = 10`, `kRows = 20`, `kTypes = 7`; each tetromino
  is a 4×4 bit mask (`rotateMask()` rotates it; the O piece does not
  rotate); `collides()` tests the active mask against walls, floor and
  locked cells; `tryMove()` and `tryRotate()` apply the six-entry kick
  table `kKicks`; `spawn()` starts at `x=3, y=0` and sets `gameOver_` if
  blocked.
- **Randomizer**: `refillBag()` Fisher–Yates shuffles types 0–6;
  `bagNext()`/`takeNext()` maintain the 3-piece NEXT preview.
- **Lock delay and gravity**: `refreshGround()` starts a 500 ms lock
  timer (`kLockDelayMs`) when a piece is grounded, allows up to 15 lock
  resets (`kMaxLockResets`) per piece; `onTimer()` advances gravity by
  `gravityMs()` from the level table (800 ms level 1 down to 50 ms for
  level ≥ 15) and locks after the delay. `softDrop()` awards 1 point per
  cell; `hardDrop()` 2 points per cell and locks immediately.
- **Line clear and scoring**: `lockPiece()` writes the piece, clears
  full rows (`clearLines()`), scores `100/300/500/800 × level_` for
  1/2/3/4 lines, updates `lines_` and `level_ = lines_ / 10 + 1`; top-out
  sets `gameOver_`. `doHold()` permits one hold per piece.
- **Rendering**: `drawBlock()` renders a bevel with dark/bright edges;
  `drawGhostBlock()` draws the ghost landing position (`mixColor`);
  `drawBoard()` draws grid, locked blocks, ghost and active piece;
  `drawPanel()` draws HOLD, NEXT, SCORE, LINES, LEVEL and control help;
  `drawOverlay()` draws PAUSED/GAME OVER. `onRepaint()` computes the
  layout from the widget rect: `cell = min(availW / 10, availH / 20)`,
  panel width clamped to 110–180 px, minimum cell 6 px, so the board
  scales with the 420×640 window.

### 35.7.3 Porting the model to txiki.js

The idea is to keep the **rules** in JavaScript and replace the native
widget layer with the `tjsXwin` loop from §35.6. This table is the
translation key:

| Native (`tetris.cc`) | txiki.js / `tjsXwin` equivalent |
|---|---|
| `WidgetWin` + `RootWidget` + `widgetXRun()` | `tjsXwin.open(width, height, title)` + a `setInterval(..., 33)` pump |
| `win.setTimer(30)` + `Widget::onTimer()` | `setInterval(..., 33)` + `Date.now()` timers for gravity and lock delay |
| `kernel_tic_ms(0)` | `Date.now()` (milliseconds) |
| `Widget::onIM()` | `tjsXwin.poll()` key codes (same `keydef.h` numbers) |
| `graph_fill_rect()` | `tjsXwin.fillRect()` |
| `graph_draw_text_font()` / `XTheme` font | the Snake 5×7 bitmap font helper (`drawText`) or rectangle-derived digits |
| `graph_get_dark_color()` / `graph_get_bright_color()` | a small JS colour-shading helper for block bevels |
| `Widget::onRepaint()` + `update()` | redraw the CPU canvas with `fillRect` and call `tjsXwin.present()` |
| `res/icon.png` + `/apps/tetris/tetris` | desktop app convention (native); a JS game is installed as a script (e.g. `/bin/snake.js`) and started with `/bin/tjs run` |

#### 1. Constants, masks and collision

Copy the native tables directly into JavaScript:

```js
const COLS = 10, ROWS = 20, TYPES = 7, NEXT = 3;
const LOCK_MS = 500, MAX_LOCK_RESETS = 15;
const COLORS = [
    0xff00e5ff, 0xffffd400, 0xffb14cff, 0xff3ddc5a,
    0xffff3b30, 0xff2f6bff, 0xffff9800,
];
const BASE_MASKS = [0x00f0, 0x0066, 0x0072, 0x0036, 0x0063, 0x0071, 0x0074];

function rotateMask(m) {
    let r = 0;
    for (let y = 0; y < 4; y++) {
        for (let x = 0; x < 4; x++) {
            if (m & (1 << (y * 4 + x)))
                r |= 1 << (x * 4 + (3 - y));
        }
    }
    return r;
}

const MASKS = BASE_MASKS.map((base, type) => {
    const rots = [base];
    for (let r = 1; r < 4; r++) rots.push(rotateMask(rots[r - 1]));
    if (type === 1) return [base, base, base, base]; // O piece
    return rots;
});

function collides(board, type, rot, x, y) {
    const m = MASKS[type][rot];
    for (let cy = 0; cy < 4; cy++) {
        for (let cx = 0; cx < 4; cx++) {
            if (!(m & (1 << (cy * 4 + cx)))) continue;
            const bx = x + cx, by = y + cy;
            if (bx < 0 || bx >= COLS || by >= ROWS) return true;
            if (by >= 0 && board[by][bx]) return true;
        }
    }
    return false;
}
```

The same 4×4 mask representation makes movement, rotation, ghost
projection and line clearing direct ports of the native methods.

#### 2. Seven-bag randomizer and the next queue

```js
let bag = [];
function bagNext() {
    if (bag.length === 0) {
        bag = [0, 1, 2, 3, 4, 5, 6];
        for (let i = bag.length - 1; i > 0; i--) {
            const j = Math.floor(Math.random() * (i + 1));
            [bag[i], bag[j]] = [bag[j], bag[i]];
        }
    }
    return bag.pop();
}
```

Keep `nextQ` as a 3-element array and `holdType`/`holdUsed` just like
the native class. `random` in QuickJS is fine for a game; use `tjs`
only if you need deterministic replay.

#### 3. Gravity, lock delay and input in the main loop

The native `onTimer` + `onIM` become one 33 ms timer that first drains
keys, then checks lock/gravity deadlines:

```js
const KICKS = [[0, 0], [-1, 0], [1, 0], [-2, 0], [2, 0], [0, -1]];
const GRAVITY_MS = [800, 720, 630, 550, 470, 380, 300, 220,
                    160, 120, 100, 85, 70, 60, 50];

setInterval(() => {
    for (;;) {
        const key = xwin.poll();
        if (key === -1) break;
        if (key === -2) tjs.exit(0);
        handleKey(key);               // Left/Right/Down, Up/X, Z, Space, C, P, R
    }

    const t = Date.now();
    if (paused || gameOver) { return; }

    if (grounded) {
        if (t - lockStart >= LOCK_MS) { lockPiece(); draw(); }
    } else if (t - lastGravity >= GRAVITY_MS[Math.min(level, 15) - 1]) {
        lastGravity = t;
        if (!collides(board, cur.type, cur.rot, cur.x, cur.y + 1)) cur.y++;
        if (collides(board, cur.type, cur.rot, cur.x, cur.y + 1)) {
            grounded = true;
            lockStart = t;
            lockResets = 0;
        }
        draw();
    }
}, 33);
```

Use `tryRotate(dir)` with the six `KICKS` exactly as in `tryRotate()`:
try `(px + kx, py + ky)` for the rotated mask and commit the first
collision-free candidate. Reset the lock timer only when grounded and
the move/rotate was accepted and `lockResets < MAX_LOCK_RESETS`, matching
`refreshGround(true)`.

#### 4. Drawing blocks, ghost and panel

A compact bevel block in JS, with a small ARGB colour-shading helper:

```js
function shade(color, f) {
    const a = (color >>> 24) & 0xff;
    const ch = c => Math.max(0, Math.min(255, Math.round(c * f)));
    return ((a << 24) | (ch((color >>> 16) & 0xff) << 16) |
            (ch((color >>> 8) & 0xff) << 8) | ch(color & 0xff)) >>> 0;
}

function drawBlock(x, y, s, color) {
    const dark = shade(color, 0.62), bright = shade(color, 1.25);
    const bevel = Math.max(2, Math.floor(s / 6));
    xwin.fillRect(x, y, s, s, dark);
    xwin.fillRect(x + 1, y + 1, s - 2, s - 2, color);
    xwin.fillRect(x + 1, y + 1, s - 2, bevel, bright);
    xwin.fillRect(x + 1, y + 1, bevel, s - 2, bright);
    xwin.fillRect(x + 1, y + s - 1 - bevel, s - 2, bevel, dark);
    xwin.fillRect(x + s - 1 - bevel, y + 1, bevel, s - 2, dark);
}
```

The rest maps one-to-one: grid lines via `fillRect(..., 1)`, ghost
blocks with low-contrast rectangles, panel text with the Snake bitmap
font. A simple layout for a 420×640 canvas is: `pad = 12`, board
`cell = Math.min((width - panel - 3 * pad) / COLS, (height - 2 * pad) / ROWS)`,
then board at left, panel on the right, overlay over the board
when paused/game over. Finish `draw()` with `xwin.present()`.

#### 5. What you gain and what you give up

- **Gain**: the whole game is JavaScript; hot-edit iteration, reuse of
  `tjs` networking (online leaderboard or multiplayer), workers for AI,
  and no C++ rebuild for rule changes. The game shares the same window
  manager, compositor, XIM and key codes as native apps.
- **Give up**: `tjsXwin` is a single raw canvas — there are no native
  widgets, system font engine, menus, dialogs, theme integration or
  separate UI thread. The native `tetris.cc` remains the natural choice
  for a polished desktop app with widget++/themes; the txiki.js port is
  the natural choice for rapid scripting, prototypes, teaching, and
  applications that need JS networking/compression/workers.

---

## 35.8 Testing, verification and debugging

### Automated checks on this branch

| Check | Command | What it proves |
|---|---|---|
| QEMU smoke | `python3 porting.qemu/test_txiki.py --workers --process --loopback` | Version, relative/absolute scripts, module URL, timers, file I/O, Worker+SAB+MessageChannel, child spawn failures, isolated loopback TCP through netd — output ends with `txiki.js smoke test PASS` |
| QuickJS host | `sh system/basic/libs/quickjs/tests/run-host.sh` | EwokOS array helpers and heap-limit accounting |
| realpath host | `sh system/basic/libc/libewoksys/tests/run_realpath.sh` | Relative/cwd/`..` canonicalization under ASan/UBSan |
| Optional libuv | `make -C projects/txiki ARCH=aarch64 HW=virt uv-tests-install` then `/bin/uv_tests` in the guest | Selected upstream libuv loop/timer/fs/TCP/UDP/thread tests with per-test fork isolation |

The build and QEMU test above were run on the AArch64 `virt` QEMU
target; the Gaokun3 factory image retest in
[`docs/txiki.md`](../../docs/txiki.md) records the same runtime on the
physical board (txiki.js 26.11.0 / QuickJS-ng 0.18.0).

### Debugging an app in the guest

- `/bin/tjs --version` proves the binary and engine are staged.
- `/bin/tjs eval "console.log(tjs.version)"` checks the runtime without
  creating files.
- Run scripts from `/home/root` so relative paths exercise
  `realpath()`; the smoke test specifically checks `hello.js`,
  `./meta.js` and absolute paths.
- Install optional test scripts with
  `make -C projects/txiki ARCH=aarch64 HW=virt js-tests-install` and run
  each file (`/bin/tjs run /home/root/hashing.js`, `serve.js`,
  `compression.js`, `posix-socket.js`, `http-fetch.js`, `ws-echo.js`).
- For graphical apps: make sure an X session is running (`x_sys` image
  with the `misa` desktop), start `/bin/tjs run /bin/snake.js` from its
  terminal, click the game window if keys do not respond, and look for
  `tjsXwin is not available in this build` if the binding was not linked
  (the project must be built with the graphical SDK).
- For native apps: `make -C porting.qemu/system ARCH=aarch64 x_sys`
  builds both `/apps/tetris/tetris` and the desktop; check
  `apps/tetris/res/icon.png` is present next to the executable for the
  launcher icon.

### Where to read more

- [`docs/txiki.md`](../../docs/txiki.md) — build commands (virt and
  Gaokun3), AArch64 smoke test, factory retest notes.
- [`projects/txiki/README.md`](../../projects/txiki/README.md) —
  complete capability notes, test transcripts, compatibility details and
  remaining work (HTTP/2 interoperability, generic TLS module, WebCrypto).
- [`system/network/libs/libwebsockets-upstream/UPSTREAM.md`](../../system/network/libs/libwebsockets-upstream/UPSTREAM.md)
  — upstream lws configuration and EwokOS patch list.
- [`system/basic/libs/quickjs/README.md`](../../system/basic/libs/quickjs/README.md)
  — QuickJS-ng revision, EwokOS allocator accounting and array helpers.

---

## 35.9 Summary

- txiki.js on EwokOS is a **complete static JavaScript application
  runtime**: QuickJS-ng 0.18.0 + upstream txiki.js 26.11.0 + libuv +
  libwebsockets v5.1.0 + wolfSSL + the EwokOS libc/socket/netd/XWin
  services, installed as `/bin/tjs`.
- Its **capabilities** cover ES modules, timers/files/streams, URL,
  hashing/compression, TCP/UDP (IPv4), HTTP(S)/WebSocket clients and
  server, Workers/MessageChannel/SAB/Atomics, child processes and a
  single-window ARGB canvas binding (`tjsXwin`).
- Its **limits are explicit**: IPv4-only sockets, stub generic TLS and
  WebCrypto, no WASM/SQLite/FFI, no watcher/signal listeners, child exit
  status always 0, and a single-canvas main-thread graphics binding.
- **Snake** shows the complete txiki.js game loop: `tjsXwin` window +
  ARGB canvas + `poll()` key queue + 33 ms libuv timer + fixed-step
  rules + `present()`.
- **Tetris** shows the native side (`Widget`/`WidgetWin`/`widgetXRun`)
  and provides the full rules blueprint — 7-bag, next/hold, wall kicks,
  lock delay, scoring and responsive drawing — that can be transcribed
  into a `tjsXwin` JavaScript game using the mapping in §35.7.
