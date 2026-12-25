# 37 Desktop 2: Native Wayland on EwokOS — Architecture, Technical Principles and User Guide

> Language: **English** | [中文](37-wayland.zh.md)
>
> Goal: understand how EwokOS's **Desktop 2** native Wayland session works:
> the wire protocol server, the `ewwl` client library, shared-memory
> buffers, the software compositor and display pipeline, desktop shell and
> resident NSH, input/IME/touch/lock handling, and the session security
> model. You will also learn how to build, publish, run and exercise the
> desktop in QEMU, and how to use its launcher, windows, workspaces,
> settings and `ewctl` control utility.
>
> This chapter builds on [12 Writing Your Own Applications](12-apps.md),
> [13 Graphics and the Window System](13-graphics.md),
> [18 Common Libraries](18-libs.md),
> [20 xwm](20-xwm.md),
> [22 xserverd Compositor](22-xserverd-render.md),
> [35 txiki.js](35-txiki-js.md) and
> [36 Native Shell (NSH)](36-nsh.md). Terms are collected in the
> [Glossary](99-glossary.md).

Every reference below points to a real file in this repository:

| Component | File |
|---|---|
| Wayland compositor, shell and services | [`system/xwin/apps/ewwayd/`](../../system/xwin/apps/ewwayd/) |
| Protocol framing and interface definitions | [`wire.h`](../../system/xwin/apps/ewwayd/wire.h), [`server.h`](../../system/xwin/apps/ewwayd/server.h), [`state.h`](../../system/xwin/apps/ewwayd/state.h) |
| Protocol server and object dispatch | [`server.c`](../../system/xwin/apps/ewwayd/server.c) |
| Wire client library | [`system/xwin/libs/ewwl/`](../../system/xwin/libs/ewwl/), [`ewwl.c`](../../system/xwin/libs/ewwl/ewwl.c), [`ewwl.h`](../../system/xwin/libs/ewwl/include/ewwl.h), [`README.md`](../../system/xwin/libs/ewwl/README.md) |
| Scene, windows and composition | [`scene.c`](../../system/xwin/apps/ewwayd/scene.c), [`wm.c`](../../system/xwin/apps/ewwayd/wm.c), [`layout.c`](../../system/xwin/apps/ewwayd/layout.c), [`snapshot-cache.h`](../../system/xwin/apps/ewwayd/snapshot-cache.h) |
| Desktop shell, launcher, panels | [`shell.c`](../../system/xwin/apps/ewwayd/shell.c), [`panel.c`](../../system/xwin/apps/ewwayd/panel.c), [`desktop.c`](../../system/xwin/apps/ewwayd/desktop.c), [`app-registry.h`](../../system/xwin/apps/ewwayd/app-registry.h) |
| Native display and input backend | [`native.c`](../../system/xwin/apps/ewwayd/native.c), [`input.c`](../../system/xwin/apps/ewwayd/input.c), [`touch.c`](../../system/xwin/apps/ewwayd/touch.c) |
| Session, privilege and limits | [`wlsession.c`](../../system/xwin/apps/ewwayd/wlsession.c), [`session.c`](../../system/xwin/apps/ewwayd/session.c), [`lock.c`](../../system/xwin/apps/ewwayd/lock.c) |
| Resident shell (P15) | [`resident.c`](../../system/xwin/apps/ewwayd/resident.c), [`resident-client.h`](../../system/xwin/apps/ewwayd/resident-client.h), [`resident-api.h`](../../system/xwin/apps/ewwayd/resident-api.h) |
| Desktop control CLI | [`ewctl.c`](../../system/xwin/apps/ewwayd/ewctl.c), [`desktop-client.h`](../../system/xwin/apps/ewwayd/desktop-client.h) |
| NSH native Wayland backend | [`system/xwin/apps/nsh/wayland.c`](../../system/xwin/apps/nsh/wayland.c), [`main.c`](../../system/xwin/apps/nsh/main.c) |
| Desktop 2 applications and resources | [`daily.c`](../../system/xwin/libs/ewwl/daily.c), [`daily.h`](../../system/xwin/libs/ewwl/daily.h), [`palette.c`](../../system/xwin/libs/ewwl/palette.c), [`system/xwin/apps/online/`](../../system/xwin/apps/online/), [`system/xwin/apps/nsh/res/p11/`](../../system/xwin/apps/nsh/res/p11/) |
| Wayland init profile | [`porting.qemu/system/etc/wayland/init.rd`](../../porting.qemu/system/etc/wayland/init.rd) |
| Build/publish and manifest verification | [`porting.qemu/system/wayland_publish.py`](../../porting.qemu/system/wayland_publish.py), [`porting.qemu/system/Makefile`](../../porting.qemu/system/Makefile) |
| QEMU launcher and tests | [`run_wayland_desktop.py`](../../porting.qemu/run_wayland_desktop.py), [`test_wayland.py`](../../porting.qemu/test_wayland.py), [`test_wayland_p15.py`](../../porting.qemu/test_wayland_p15.py), [`test_wayland_p15_recovery.py`](../../porting.qemu/test_wayland_p15_recovery.py), [`test_wayland_p30_matrix.py`](../../porting.qemu/test_wayland_p30_matrix.py) |
| Upstream Wayland client conformance | [`system/xwin/apps/ewwayd/tests/README.md`](../../system/xwin/apps/ewwayd/tests/README.md), [`test_upstream.py`](../../system/xwin/apps/ewwayd/tests/test_upstream.py) |
| Userland POSIX IPC backend for the unchanged kernel | [`posix_ipc.c`](../../system/basic/libc/libewoksys/ewoksys/src/posix_ipc.c), [`proc.c`](../../system/basic/libc/libewoksys/ewoksys/src/proc.c) |

---

## 37.1 Why a native Wayland desktop

EwokOS's original desktop uses **xserverd** as a compositor, **xwm** (MisaWM)
for window policy, and **libx/libx++/Widget++** for X-style clients. That stack
is compact and proven, but it has its own window protocol and cannot speak the
Wayland protocol to upstream clients.

**Desktop 2** adds an independent, optional native Wayland session:

- **Standard Wayland wire semantics.** A real Wayland server implements the
  object/revision model (`wl_display`, `wl_registry`, `wl_compositor`,
  `wl_shm`, `xdg_wm_base`, `wl_output`, `wl_seat`,
  `wl_data_device_manager`) plus EwokOS extensions (`ew_window_v1`,
  `ew_text_v1`, `ew_input_v1`, `ew_gesture_v1`). The conformance tests compile
  upstream `libwayland-client` 1.23.1 against the server, so the server is not
  only a private protocol.
- **A direct display path.** In native mode `ewwayd` talks to
  `/dev/displayman`/`displayd` and renders straight to the display backend;
  `xserverd`, `xwm` and `/dev/x` are absent. This is the profile selected by
  `etc/wayland/init.rd`.
- **Software composition tuned for QEMU and touch panels.** A CPU rasteriser
  composites windows, decorations, popups, shell panels and the cursor with
  per-output damage rectangles, snapshot reuse and logical/physical scaling
  (100%/150%/200%, rotation and split logical outputs).
- **A complete desktop shell.** Desktop 2 adds launcher/search, a three-part
  top bar, a dock, dynamic workspaces with smart tiling, overview, control
  centre, notifications, settings, themes, lock screen, display standby,
  clipboard/drag-and-drop, plugins, screenshots and daily applications.
- **An optional resident NSH shell.** The P15 resident NSH worker renders the
  panel/launcher/overview UI from compositor snapshots while all validation,
  hit-testing, input and fallback stay in `ewwayd`.
- **Privilege separation and bounded resources.** `wlsession` is the only
  setuid boundary; it drops to the desktop account before exec'ing the
  compositor. Client tables, buffer sizes, connection counts, session memory
  budgets and timeouts are fixed and validated.

### Scope and non-goals

Desktop 2 is a Wayland **protocol server + desktop environment**, not a Linux
userspace distribution. It does not run Linux ELF binaries, GTK, Qt, a
full `libwayland` toolkit or GPU Wayland protocols such as `linux-dmabuf`.
The built-in `ewwl` client speaks the subset needed by EwokOS applications
and the conformance probe; full toolkit support requires separate ports.

---

## 37.2 Architecture at a glance

```text
  Applications / NSH apps / palette / ewctl / conformance clients
                 │
                 │  Wayland wire protocol (word stream + SCM_RIGHTS fds)
                 │  AF_UNIX: /tmp/wayland-0   (libewwl or upstream libwayland-client)
                 ▼
  ┌──────────────────────────────────────────────────────────────────────┐
  │ ewwayd  (single compositor process, one event loop)                  │
  │                                                                      │
  │  server.c   wire framing, object tables, dispatch, queues, fds       │
  │  scene.c    window scene, decorations, clipping, composition         │
  │  wm.c/layout.c  focus, tiling, workspaces, modes, tabs               │
  │  shell.c/panel.c/desktop.c  launcher, bar, dock, settings, state     │
  │  resident.c P15 resident NSH validation, snapshot, fallback          │
  │  input.c/touch.c  seat, pointer, keyboard, IME, touch/gestures       │
  │  native.c   display outputs, scaling, damage, present, standby       │
  │  services.c / plugins.c / capture / lock / session                   │
  └───────┬──────────────────────────┬────────────────────┬──────────────┘
          │                          │                    │
          ▼                          ▼                    ▼
  /dev/displayman → displayd    /dev/keyb0 /dev/mouse0   /apps/nsh/wlnsh
  → fbdisplayd → ramfb/panel    evdev input drivers      --resident (P15)
```

### 37.2.1 The desktop profile and the session process

Native Wayland uses its own init profile. Instead of starting `xserverd`,
`xmouse`, `xim_none` and `x/xsession`, `porting.qemu/system/etc/wayland/init.rd` starts
the basic device services (`displaymand`, `fbdisplayd`, `fontd`, `keybd`,
`moused`, `g2dd`, `netd`, ...) and finally:

```text
@/bin/bgrun /bin/wlsession
```

`wlsession` is a tiny setuid boundary (imported into the capability policy as
the replacement for `/bin/x/xsession`):

1. resolves the `misa` account;
2. verifies uid/gid and switches to that user with `setgid`/`setuid`;
3. sets `HOME`, `USER`, and `WAYLAND_DISPLAY=/tmp/wayland-0`;
4. optionally runs the supervised profile (`supervisor.h`) or directly
   `proc_exec("/apps/ewwayd/ewwayd native")`.

Within `ewwayd`, `native_init()` refuses to start unless the process really is
the session user and `/dev/x` is absent. That guarantees the Wayland session
owns the physical display and cannot accidentally coexist with an X server.

### 37.2.2 One process, one event loop

`ewwayd` is intentionally a single process with one event loop. On the native
path (`direct_session()` in `server.c`):

```text
loop:
  native_poll()            read evdev input, touch/gesture state, display tick
  resize snapshot trim     bound spare allocation
  services_tick()          clock/network/battery/volume/brightness update
  iterate():
    accept_one()           accept new AF_UNIX client connections
    drag_tick()            drag/drop animation
    shell_tick()           panels, launcher, notifications, P15 resident tick
    receive()              nonblocking recvmsg from every client link
    input_refresh()        pointer/keyboard/touch event delivery
    if now >= next_frame:
      draw dirty windows / native_present()  (16 ms budget)
      deliver frame callbacks and wl_buffer.release
    desktop_publish()      publish state snapshot to observers/NSH
    flush()                nonblocking sendmsg to every client link
  wait_native()            poll listener + client sockets (4–24 ms timeout)
```

The loop never blocks in a client request: `recvmsg`/`sendmsg` are
nonblocking, message lengths are checked before dispatch, and each client has
bounded input/output queues, object tables and buffer quotas. A client that
stalls, times out or sends a malformed object is disconnected without taking
down other clients or the compositor.

A **nested** mode also exists (`nested_session()`): `ewwayd` opens a window
inside the existing X server (`xserverd`) and runs the same protocol/compositor
inside it. It is useful for testing the protocol without replacing the default
desktop. The native profile does not use it.

### 37.2.3 Module responsibilities

| Module | Responsibility |
|---|---|
| [`wire.h`](../../system/xwin/apps/ewwayd/wire.h) | Protocol opcode/word framing, global interface names and versions |
| [`server.c`](../../system/xwin/apps/ewwayd/server.c) | Connection accept/read/write, object lookup/create/remove, request dispatch, pool/buffer lifetime, compositor iterate loop |
| [`state.h`](../../system/xwin/apps/ewwayd/state.h) | Fixed-size connection, pool, buffer, region, callback and window tables |
| [`scene.c`](../../system/xwin/apps/ewwayd/scene.c) | Window scene painting, title bars, shadows, hit regions, focus rings, popups, clipping |
| [`wm.c` / `layout.c`](../../system/xwin/apps/ewwayd/wm.c) | Focus/stacking, workspace assignment, smart tiling, floating/tile/scroll layouts, modal rules |
| [`shell.c` / `panel.c`](../../system/xwin/apps/ewwayd/shell.c) | Launcher search, top bar, dock, overview, control centre, notifications, keyboard/IME, app launch |
| [`desktop.c` / `desktop-api.h`](../../system/xwin/apps/ewwayd/desktop.c) | Versioned desktop state snapshots and control actions used by NSH, `ewctl` and tests |
| [`resident.c` / `resident-client.h`](../../system/xwin/apps/ewwayd/resident.c) | P15 resident NSH child lifecycle, command validation, snapshot handoff, fallback |
| [`input.c` / `touch.c`](../../system/xwin/apps/ewwayd/input.c) | evdev translation, focus/grab/seat bindings, IME/preedit/commit, touch-to-pointer emulation, gestures |
| [`native.c`](../../system/xwin/apps/ewwayd/native.c) | Display heads, scaling/rotation/split outputs, output damage, CPU presentation, cursor/standby/input polling |
| [`services.c`](../../system/xwin/apps/ewwayd/services.c) | Device status sampler (clock, network, battery, volume, brightness) in a helper process |
| [`theme.c` / `theme.h`](../../system/xwin/apps/ewwayd/theme.c) | Design tokens, palettes, dark/reduced-motion state, theme preview/apply/cancel |
| [`plugins.c` / `services.c`](../../system/xwin/apps/ewwayd/plugins.c) | Declarative plugin metadata, status modules, resource cleanup |
| [`lock.c`](../../system/xwin/apps/ewwayd/lock.c) | Lock screen, password verification, shortcut/menu isolation, state redaction |
| [`session.c`](../../system/xwin/apps/ewwayd/session.c) | Per-session memory/connection budgets and timeout accounting |

---

## 37.3 Wayland protocol layer

### 37.3.1 Wire format

`wire.h` defines the message framing used by both `ewwl` and `ewwayd`:

```c
typedef uint32_t word;
static inline word header(unsigned opcode, unsigned words) {
    return (words * 4u << 16) | opcode;
}
```

A message is an array of native-endian 32-bit words:

```text
+----------------------+------------------------------+-------------------...
| object id (uint32)   | (size_words << 16) | opcode  | arguments...
+----------------------+------------------------------+-------------------...
```

`size_words` counts the header and all argument words, including any string
padding to a 32-bit boundary. The server's `receive()` buffers partial reads,
checks that `bytes >= 8`, `bytes <= input buffer`, and `bytes % 4 == 0`, then
dispatches each complete message. Client object IDs are allocated by the
client; the server keeps per-connection tables and validates every ID before
use (unknown, duplicate, out-of-range or wrong-kind IDs are rejected with
`EWWAYD_REJECT`). Object destruction returns `delete_id` so clients can safely
recycle IDs.

### 37.3.2 Globals and EwokOS extensions

`wire.h` and `server.c` implement the following registry globals:

| Interface | Purpose / key requests |
|---|---|
| `wl_display` | `sync` (roundtrip callback), `get_registry` |
| `wl_registry` | `global` announcements, `bind` |
| `wl_compositor` | `create_surface`, `create_region` |
| `wl_surface` | `attach`, `damage`, `damage_buffer`, `frame`, `commit`, `damage`/transform/scale requests |
| `wl_shm` | `create_pool`, `create_buffer`, pixel formats (`xrgb8888`/`argb8888`) |
| `wl_buffer` | buffer lifetime; server sends `wl_buffer.release` after copy/use |
| `wl_callback` | `wl_callback.done` frame acknowledgement |
| `xdg_wm_base` | `ping`/`pong`, `create_positioner`, `get_xdg_surface` |
| `xdg_surface` / `xdg_toplevel` | configure/ack, title, app_id, min/max size, move/resize, set state, close |
| `wl_output` | geometry, mode, scale, transform, `enter`/`leave`, done |
| `wl_seat` / `wl_pointer` / `wl_keyboard` / `wl_touch` | pointer enter/motion/button/axis, keyboard keymap/key/modifiers, touch down/up/motion/frame/cancel |
| `wl_data_device_manager` / data source/offer/device | selection and drag-and-drop, MIME negotiation, FD transfer |
| `ew_window_v1` | EwokOS shell-managed child windows, modal dialogs, window modes/state |
| `ew_input_v1` | editor role, IME preedit/commit and focused text input |
| `ew_gesture_v1` | touch/gesture enablement and extended gesture events |
| `ew_text_v1` | clipboard, desktop control/state queries, theme and preferences interface |

The server implements standard handshakes: `wl_display.get_registry` +
`wl_display.sync`, binding globals via `wl_registry.bind`, initial
`xdg_toplevel.configure` + `xdg_surface.ack_configure`, `xdg_wm_base.ping` →
`pong`, frame callback completion, and `wl_buffer.release` after the
compositor has copied or finished with a buffer. It also implements
`xdg_popup`/`xdg_positioner` for tooltips and menus, and EwokOS's
`ew_window_v1` for modal/child windows sharing one client connection.

### 37.3.3 The `ewwl` client library

[`libewwl`](../../system/xwin/libs/ewwl/README.md) is the small C client used
by EwokOS Wayland applications and by NSH's native backend:

- `ewwl_open(title, w, h)` creates an independent connection and a top-level
  window; `ewwl_open_app(title, w, h, app_id, token)` adds the startup
  identity token for single-instance/launch verification;
- `ewwl_open_child(parent, title, w, h, modal)` creates a child/modal window
  sharing the parent's connection (up to 12 windows per connection);
- `ewwl_poll(window, event)` pumps a bounded batch of nonblocking reads and
  returns application events: `EWWL_RESIZE`, `EWWL_FOCUS`, `EWWL_CLOSE`,
  `EWWL_FRAME`, `EWWL_KEY`, `EWWL_TEXT`, `EWWL_PREEDIT`, `EWWL_MOTION`,
  `EWWL_BUTTON`, `EWWL_AXIS`, touch/gesture events, `EWWL_THEME`,
  `EWWL_SETTINGS`, `EWWL_STATE`, ...
- `ewwl_present()` / `ewwl_present_damage()` copy a tightly packed XRGB8888
  image into a shared `wl_shm` buffer and submit it with surface damage;
  `EWWL_FRAME`/buffer release tells the client when the buffer can be reused;
- `ewwl_copy()`/`ewwl_paste()` use the `ew_text_v1` text clipboard extension;
- `ewwl_enable_touch()`, `ewwl_enable_theme()`, `ewwl_set_input()` opt into
  logical touch coordinates, theme snapshots and the editor IME role;
- `ewwl_wait()` waits for any connection in a multi-window application.

Applications typically run one event loop thread and pump every live handle.
A stalled window queues up to a bounded number of events and then fails
independently; a socket error affects all windows on that connection.

### 37.3.4 Protocol conformance and upstream clients

The test harness in [`system/xwin/apps/ewwayd/tests/README.md`](../../system/xwin/apps/ewwayd/tests/README.md)
builds a probe with upstream `libwayland-client` 1.23.1, `libffi` 3.4.4 and
`wayland-protocols` 1.44 using the official protocol scanner. It does not
include `ewwayd`'s private `wire.h`; it speaks the standard wire protocol and
verifies:

- registry discovery, sync, configure/ack and `wl_shm` frame submission;
- `wl_buffer.release` and frame callbacks;
- `xdg_popup` relative placement;
- two logical outputs split on one physical ramfb;
- `wl_data_device_manager` selection and drag-and-drop with memfd transfer.

This separates "the compositor accepts our hand-written client" from "the
compositor implements standard Wayland semantics".

---

## 37.4 Shared-memory buffers, damage and composition

### 37.4.1 Client buffers (`wl_shm`)

Wayland clients draw pixels into their own software buffers:

```text
client                                  ewwayd
──────                                  ──────
memfd/shm segment ── wl_shm.create_pool ───────┐
      │                                         │
      ├── mmap RW                               ├── mmap RO (server)
      │                                         │
create_buffer(offset,w,h,stride,format) ── pool/buffer table, refs++
attach(buffer) + damage(rects) + commit ── pending surface state
                                             │
                                  snapshot copy / composition
                                             │
       wl_buffer.release + wl_callback.done ◄─ after copy/use
```

- `wl_shm` pools are mapped by the server with read access; the **client**
  remains the writer until it submits a new frame.
- A buffer may be attached, copied, and then released; the client must wait
  for `wl_buffer.release`/`EWWL_FRAME` before overwriting it. The compositor
  keeps snapshot/reference accounting so a resize or a late release cannot
  free a buffer still visible in a scene or output.
- Per-connection limits (`state.h`): at most **16 pools**, **32 buffers**,
  buffer width/height ≤ **4096** pixels, pool ≤ **16 MiB**, plus session-wide
  budgets in `session.c` (maps 64 MiB, images 64 MiB, total 96 MiB).

#### On the unchanged upstream kernel

The upstream EwokOS kernel in this branch has no `SYS_IPC_MSG` and no kernel
POSIX IPC/memfd implementation. The Wayland stack still uses the same
`ewwl`/`ewwayd` protocol, with a userland transport layer in
[`posix_ipc.c`](../../system/basic/libc/libewoksys/ewoksys/src/posix_ipc.c):

- AF_UNIX sockets/socketpair, `bind`/`listen`/`connect`/`accept`, stream
  send/receive and `poll` are emulated with keyed SysV shared-memory rings;
- `memfd`, `ftruncate`, `mmap`/`munmap` and `SCM_RIGHTS` descriptor passing
  are emulated over SysV shared-memory segments and a process-local handle
  table;
- `fork()` re-attaches shared segments and uses a small parent/child
  acknowledgement handshake; the creating process keeps a “keeper” attachment
  so a segment survives until the last user closes it.

Consequently `wl_shm` works without kernel changes, but it is an emulation:
segment creation/destruction is handled in userland, `SCM_RIGHTS` is limited
to the one-fd-per-message subset used here, and failures are conservative.

### 37.4.2 Damage and snapshots

Clients can submit up to 16 damage rectangles (`EWWL_MAX_DAMAGE`), or a
null/empty list for a full frame. The server maintains:

- surface damage accumulated from `wl_surface.damage`/`damage_buffer`;
- per-window snapshot copies in `snapshot-cache.h`;
- scene dirty rectangles (`damage_t` in `damage.h`), with old **and** new
  geometry added for moves, resizes, de-decoration and closing;
- per-output pending damage in `native.c`, clipped to output bounds and
  expressed in physical pixels.

If a snapshot can be reused, the server skips a full copy; a cursor move only
saves/restores the small cursor rectangle and does not redraw the wallpaper or
other windows. Output damage is batched; if a head is busy, it is retried
later without overwriting an in-flight scanout buffer. `EW_P5_TRACE` logs
`P5_FRAME`/`P5_RESOURCE` records for copying bytes, rectangle count and
presentation timing.

### 37.4.3 Scene composition and display pipeline

`scene_paint()` paints the logical desktop in layers:

1. wallpaper/background;
2. windows in stacking order with rounded corners, shadows, title bars and
   window controls;
3. focus outline, overlays, popups/menus/tooltips and drag icons;
4. shell panels (top bar, dock, OSD, overview, lock screen) painted by
   `shell.c`/`panel.c`/`lock.c` or by the P15 resident NSH result;
5. the software cursor (kept outside the scene snapshot).

`native.c` handles one or more display heads discovered through
`/dev/displayman`:

- `wayland_scale` in `/etc/display.json` selects 100%, 150% or 200%; with
  `wayland-p12` the DPI profile drives logical size, font scale and touch
  targets;
- `rotate` rotates the output and `wayland_split=2` splits one physical
  framebuffer into two logical outputs (each exposed as a separate
  `wl_output`);
- `display_fetch_graph()` gives the output canvas; `display_set_dirty()` +
  `display_flush()` submit dirty rectangles to `displayd`/`fbdisplayd`;
- the compositor is **CPU software rendering** (`P20_RENDER backend=cpu`);
  it never hands private desktop pixels to G2D;
- `native_sleeping()`/standby blanks output and throttles the loop.

---

## 37.5 Windows, desktop shell and the resident NSH shell

### 37.5.1 Window management

A Wayland application has one or more **surfaces**; a top-level surface is an
`xdg_toplevel` (or an `ew_window_v1` child). `connection_t` in `state.h`
groups the client link, its `peer_t` objects, surface snapshots, pool/buffer
tables, input/output queues, selection/drag state and application identity.
`clients[]` are independent window slots (up to 32), while `links[]` (up to
16) own sockets and shared object tables.

Window behaviour is implemented in `wm.c`, `layout.c` and `scene.c`:

- **Modes**: normal, maximized, fullscreen, left/right tiled, tiled, floating;
  desktop/tablet/hybrid shell modes change spacing and touch target sizes;
- **Workspaces/spaces**: up to 10 named workspaces, each with a layout mode
  (`floating`, `tile`, `scroll`, `smart`), split ratio, and optional app
  home workspace assignment;
- **Smart tiling**: new windows tile or float according to the workspace,
  with divider movement, focus cycling, swap/direction/step operations and
  tab groups;
- **Decorations**: the shell draws title bars with title text, close/minimize
  and maximize controls, hit regions, hover/active feedback and shadow; the
  compositor itself handles move/resize drags and edge snap;
- **Popups/modal**: xdg positioner constrained to the output, `xdg_popup`
  dismiss/grab, EwokOS modal child windows and a single owner/active window
  model;
- **Overview and dock**: live window previews, workspace previews, drag
  targets, auto-hide dock and show-desktop.

### 37.5.2 Desktop shell and app registry

`shell.c` owns the desktop shell and the application launch policy:

- `app-registry.h` is an append-only table of stable app IDs and commands:
  `org.ewokos.notes`, `calc`, `counter`, `palette`, `gallery`, `gomoku`,
  `activity`, `files`, `terminal`, `settings`, `images`, `editor`,
  `calendar`, `network`, `browser`, `media`, `desktop`. The launcher and
  `ewctl` refer to app IDs, **not** arbitrary command lines;
- launching checks for an existing window/instance, pending launch tokens,
  process PID/UUID identity and a one-time `EW_START_TOKEN`; repeated
  launches focus the existing window instead of spawning duplicates;
- launch feedback (`SHELL_LAUNCH`, `SHELL_WINDOW`, `P11_START`, `P11_READY`)
  and failure/retry accounting are shown in the shell;
- the launcher searches applications, Chinese/Pinyin names, windows,
  registered commands, local files (bounded first-level home scan), recent
  documents, settings, themes, calculator expressions and plugins;
- panels and overlays: top bar (three-part layout: workspace/session/app
  menu, clock/status, quick controls), dock (pinned/running apps, pages,
  auto-hide), spaces/workspace, overview, control centre (volume,
  brightness, network, theme, lock/standby, session), notifications/OSD,
  soft keyboard and Pinyin candidate panel;
- `desktop.c` publishes a versioned snapshot (`desktop_state_t` in
  `desktop-api.h`) and accepts control actions (`DESK_LAUNCH`, `DESK_FOCUS`,
  `DESK_PIN`, `DESK_MODULE`, `DESK_THEME_*`, `DESK_SPACES_*`, `DESK_KEYS`,
  ...). `ewctl` uses the same `ew_text_v1` control channel over a separate
  connection.

Dialogs and system surfaces are drawn by the compositor; native fallback
continues to work if the NSH resident shell is disabled or fails.

### 37.5.3 The P15 resident NSH shell

P15 is an optional optimisation and shared design system: instead of the
compositor drawing every shell pixel in C++, a controlled `wlnsh --resident`
worker produces the panel/launcher/overview draw list from a compositor
snapshot.

**Data flow** (`resident.c`, `resident-api.h`):

1. `ewwayd` starts a child `wlnsh --resident <endpoint> <parent_pid> <uuid>`
   inside the desktop session (only deterministic children, no third-party
   script loading);
2. the compositor collects `resident_state_t`: epoch, module mask, workspace,
   dock/overview state, windows/app IDs, current search query/OSD/theme/
   services, up to 32 window records;
3. the worker renders a bounded `resident_frame_t` (up to **384** draw
   records) using the same NSH JSX element constructors and palette as normal
   NSH apps;
4. the compositor validates every returned record: single-bit module mask,
   allowed kind (rect/text/hit/icon/preview), font/radius/opacity bounds,
   coordinates inside the snapshot, valid module ownership, text NUL
   termination, etc.; only valid records are copied to `rs.frame`;
5. input hit-testing and action dispatch remain in `ewwayd`; application
   pixels are always drawn by the compositor and never exposed to the worker.

**Modules** are bit flags: `RS_BAR=1`, `RS_DOCK=2`, `RS_SPACES=4`,
`RS_LAUNCHER=8`, `RS_OVERVIEW=16`, `RS_CONTROL=32`, `RS_NOTICES=64`,
`RS_OSD=128` (`RS_ALL=255`). `ewctl modules` reports requested vs active
modules; `ewctl module <name> on|off` toggles a module for the current session;
disabling a module makes the native C++ implementation take over that area.

**Failure handling**:

- one outstanding snapshot/borrow at a time; response deadline 4 s;
- 1.5 s keepalive pulse when idle; stable operation for 60 s clears failure
  count;
- consecutive failures retry after 250 ms/500 ms, and after the third failure
  `resident.c` switches to native shell fallback (`P15_NATIVE reason=...`);
- lock/standby suspends the worker; `P15_START`, `P15_READY`,
  `P15_FRAME`, `P15_REJECT`, `P15_RESTART` log lines make the state visible to
  tests;
- sender PID/uuid and buffer size/rights are checked on every delivery;
  invalid senders receive an immediate rejected reply (`P15_REJECT`).

On the unchanged kernel (`origin-kernel`/current branch), the kernel's
`SYS_IPC_MSG` is unavailable. The resident mailbox is therefore implemented
in existing application code in
[`resident-client.h`](../../system/xwin/apps/ewwayd/resident-client.h) and
[`resident.c`](../../system/xwin/apps/ewwayd/resident.c): keyed SysV shared
memory queues, local buffer handles and `shmget`/`shmat`/`shmdt`, PID/UUID
authentication and the same borrow/reply validation. This keeps the P15
protocol semantics while using only existing kernel facilities; see
section 37.8 for the validation workflow.

---

## 37.6 Input, IME, touch, lock and standby

### 37.6.1 Keyboard and pointer

`native.c` opens `/dev/keyb0` and `/dev/mouse0`; `input.c` translates evdev
events into seat events:

- keyboard focus follows the focused surface; keymap is sent to clients when
  `wl_keyboard` is bound; modifiers (Shift/Ctrl/Alt/Caps/Super) are tracked;
- `EWWL_KEY` reports physical evdev codes for shortcuts; `EWWL_TEXT` reports
  committed printable text (the built-in keymap is US layout, with shell IME
  commits additionally delivered as text); `EWWL_PREEDIT` gives composition
  feedback for editors;
- pointer enter/leave, motion, buttons, scroll axes and frame events are
  delivered with surface-local coordinates; hover state drives shell/theme
  feedback;
- a client can be focused/grab-owned by the shell for drag/resize or popup
  grabs; `set_focus()` and `input_focus()` arbitrate between shell, lock and
  client surfaces.

The keyboard map is supplied as a shared-memory descriptor attached to the
`wl_keyboard.keymap` event. On the unchanged kernel this path uses the same
userland `SCM_RIGHTS`/memfd emulation described in 37.4.1.

### 37.6.2 Touch and gestures

`touch.c` implements a touch state machine over evdev touch events (and the
virtio-tablet/touch test feed):

- single-finger tap, long-press, drag and fling/scroll with pointer emulation
  and touch slop;
- two-finger pinch/zoom (relative scale in 24.8 fixed point) and two-finger
  scroll;
- three-finger workspace swipe and edge gestures; gesture arbitration with
  client `ew_gesture_v1` subscriptions;
- touch capture/cancel, pointer ownership and shell gesture actions
  (workspace switch, overview, dock reveal) share the same action table as
  keyboard shortcuts;
- `EW_P7_INJECT` builds can replay a recorded touch stream for tests; a
  production compositor never exposes that injection path.

`ewwl_enable_touch()` makes a client receive logical touch coordinates and
gesture events from `ew_gesture_v1`.

### 37.6.3 IME, Pinyin and soft keyboard

The shell owns the Chinese Pinyin input method and soft keyboard:

- `Pinyin.inc` provides a bounded dictionary and phrase table (`nihao`,
  `shijie`, `zhongwen`, ...); composition is shown as preedit and commits
  UTF-8 text to the focused editor;
- `ew_input_v1` lets a client announce an editor role and receive
  `preedit`/`commit` events; normal applications receive committed text via
  `EWWL_TEXT`;
- the soft keyboard is a shell surface with letter/page/candidate keys,
  `Ctrl+Space` toggles Pinyin, and focus changes cancel composition safely;
- IME is available on the lock screen and in launcher search; launcher
  supports Chinese Pinyin text matching.

### 37.6.4 Lock screen and display standby

`lock.c` implements a shell-owned lock screen:

- `Ctrl+Alt+L` locks; keyboard shortcuts, launcher, menus and desktop
  actions are rejected while locked (`P15_LOCK_ISOLATED` on the resident
  shell path);
- the lock screen asks the session/auth service for password verification;
  failed and successful attempts are bounded and logged without printing the
  password;
- the desktop state snapshot is redacted while locked/standby (revision 0);
- `Ctrl+Alt+S` enters display standby; any key/pointer wakes; the lock state
  remains until login, and applications/window state are preserved.

### 37.6.5 Shortcuts

`shortcuts.h` is the single action table used by the help screen, keyboard
dispatch, `ewctl`, and tests. Defaults include:

| Action | Default chord | Action | Default chord |
|---|---|---|---|
| Open terminal | `Alt+Enter` | Open editor | `Alt+E` |
| New terminal window | `Alt+Shift+Enter` | Move divider left/right | `Alt+Minus` / `Alt+Equal` |
| Previous / next workspace | `Alt+PageUp` / `Alt+PageDown` | Smart tiling | `Alt+I` |
| Desktop / tablet / hybrid mode | `Ctrl+Alt+D` / `T` / `H` | Toggle tiled titles | `Ctrl+Alt+B` |
| Toggle floating | `Alt+T` | Switch windows | `Alt+Tab` |
| Close window | `Alt+F4` | Reveal dock | `Alt+B` |
| Apps and commands | `Alt+Space` | Overview | `Alt+O` |
| Show desktop | `Alt+D` | Notifications | `Alt+N` |
| Control centre | `Alt+C` | Toggle soft keyboard | `Ctrl+Alt+K` |
| Reload shortcuts | `Ctrl+Alt+R` | Shortcut guide | `Alt+F1` |
| Lock | `Ctrl+Alt+L` | Display standby | `Ctrl+Alt+S` |

Users can edit shortcuts through `~/.config/.../keyboard.json`-style settings
UI (`Ctrl+,`), with conflict detection: swapping two keys is allowed only if
the final map has no duplicate chord. `Ctrl+P` in launcher toggles pin for
the selected application; use the top-bar workspace buttons or
`Alt+PageUp`/`Alt+PageDown` to switch workspaces.

---

## 37.7 Session security, limits and resilience

### 37.7.1 Privilege model

- The only setuid entry is `wlsession` (capability policy `etc/basic/cap.json`
  rewrites `xsession` to `wlsession` in `wayland_publish.py`); it drops all
  root capability before exec'ing `ewwayd native`.
- `native_session()`/`native_init()` verify the process uid/gid equals the
  `misa` account and `/dev/x` does not exist; a Wayland session cannot be
  hidden inside an X session.
- Client code runs in separate processes and separate Wayland connections.
  The compositor never passes desktop state or private pixels to ordinary
  clients; P15 shell state goes only to the authenticated resident child.
- The launcher/`ewctl` operate on app IDs and registered actions, not arbitrary
  shell command strings; file operations are bounded to the user home and
  explicit dialogs; themes accept only validated colour/style data, never
  external scripts.
- `EW_P7_INJECT` / test touch replay exists only in dedicated test builds,
  never in the production profile.

### 37.7.2 Fixed resource tables and budgets

From `state.h`:

```text
LINKS=16   CLIENTS=32   WINDOWS=12   OUTPUT_FDS=8
POOLS=16   BUFFERS=32   REGIONS=8    RECTS=32
CALLBACKS=16  CONFIGS=64  MAX_SIDE=4096  MAX_POOL=16 MiB
```

From `session.c`: per-session aggregate limits `maps=64 MiB`,
`images=64 MiB`, `total=96 MiB`, plus connection/handshake/stall deadlines.
Every id/argument array is bounds-checked before use; unknown objects,
overflowing lengths and invalid enum values fail only the offending request
or connection. A client crash cleans its link's pools, buffers, popups,
offers, pending frames and connections; a stopped client is reaped by
timeout and its session budget is returned.

### 37.7.3 Recovery and release verification

- `wlsession` can be built with the optional supervised profile (`WL_P10_BOOT`);
  the compositor itself owns session recovery state (P10/P20) and releases
  display state on standby/lock.
- P15 resident failures are contained: up to two retries, then native
  desktop fallback; `ewctl module all on` re-arms after recovery; a stalled
  renderer is cancelled after the 4 s deadline without losing application
  windows.
- `wayland_publish.py` stages and validates each published release: it builds
  a fresh rootfs with `WAYLAND=yes`, applies `etc/wayland/init.rd`, rewrites
  the capability policy, adds P11/P12/P15/P17 selector files, checks policy
  and file inventory, creates a 1024 MiB ext3 image, and writes
  `manifest.json`. `wayland-verify` re-hashes the tree and image; updates are
  atomic pointer switches with a `previous` rollback target and prune only
  old verified releases.

---

## 37.8 Building the Desktop 2 image

### 37.8.1 Prerequisites

- AArch64 bare-metal cross toolchain (`aarch64-none-elf-gcc`/`ld`), QEMU
  (`qemu-system-aarch64`), `mke2fs`, `debugfs`, `e2fsck` (e2fsprogs).
- For `NSH=yes`: the NSH Rust/QuickJS/ewebview dependencies described in
  [Chapter 36](36-nsh.md), and the `projects`/`hardwares` submodules.
- On macOS Apple Silicon, HVF (`--hvf`) is recommended; other hosts can use
  TCG.

### 37.8.2 Build and publish

From the repository root:

```sh
make -C porting.qemu/kernel ARCH=aarch64 PAGE_SIZE=16k QEMU_MEM=1024 -j4
make -C porting.qemu/system ARCH=aarch64 x NSH=yes WAYLAND=yes -j4

# Build a native Desktop 2 image with P11/P12/P15/P17 features enabled:
make -C porting.qemu/system ARCH=aarch64 FS=ext3 \
  NSH=yes P11=yes P12=yes P15=yes P17=yes wayland-sd

# Verify the published tree/image manifest:
make -C porting.qemu/system ARCH=aarch64 wayland-verify
```

The publish script places staged releases under
`porting.qemu/system/.wayland-aarch64/`, and atomically points:

- `porting.qemu/system/root_aarch64_wayland.img` → current `root.img`
- `porting.qemu/system/build_aarch64_wayland` → current `rootfs`
- `porting.qemu/system/wayland_aarch64.manifest.json` → current manifest

Selectors are tiny files in the rootfs: `/etc/wayland-p11`,
`/etc/wayland-p12`, `/etc/wayland-p15`, `/etc/wayland-p17` (contents `1\n`).
They opt into:
- P11: daily apps/launcher integration (`notes`, `calc`, `palette`, `files`,
  `terminal`, `settings`, `images`, `editor`, `calendar`, `network`,
  `browser`, `media`);
- P12: DPI/scale and display preference handling;
- P15: resident NSH shell (requires P12 and NSH=yes);
- P17: extended shortcuts, touch/gesture interaction and IME/input modes
  (requires P15).

`wayland` builds the release tree without creating a disk image;
`wayland-sd` also builds the 1024 MiB ext3 image and sets the misa home
ownership/permissions; `wayland-update`, `wayland-rollback` and
`wayland-prune` maintain release history.

The image's `etc/init.rd` is copied from
[`porting.qemu/system/etc/wayland/init.rd`](../../porting.qemu/system/etc/wayland/init.rd),
and `etc/cap.json` replaces `/bin/x/xsession` with `/bin/wlsession`.

### 37.8.3 QEMU launch

The simplest way is the dedicated launcher:

```sh
python3 porting.qemu/run_wayland_desktop.py --hvf
# other hosts:
python3 porting.qemu/run_wayland_desktop.py
```

It launches the kernel and the published `root_aarch64_wayland.img` with a
read-only base and a per-run copy-on-write overlay (`snapshot=on`), no
network and no listening ports. Options:

```text
--kernel PATH     kernel8.img (default porting.qemu/kernel/kernel8.img)
--image PATH      Wayland root image (default porting.qemu/system/root_aarch64_wayland.img)
--hvf             use Apple Silicon HVF instead of TCG
--headless        wait for Desktop 2 startup markers and exit
--timeout SEC     timeout for --headless (default 120)
```

The equivalent raw QEMU invocation used by the launcher is:

```sh
qemu-system-aarch64 \
  -M virt,highmem=on,gic-version=3,accel=hvf -cpu host \
  -m 1024 -smp 4 \
  -display cocoa,zoom-to-fit=on \
  -serial file:/tmp/wayland-serial.log \
  -device ramfb \
  -kernel porting.qemu/kernel/kernel8.img \
  -drive file=porting.qemu/system/root_aarch64_wayland.img,format=raw,id=blk0,if=none,snapshot=on \
  -device virtio-blk-device,drive=blk0 \
  -nic none \
  -device virtio-tablet-device -device virtio-keyboard-device
```

Expected serial markers on a healthy start:

```text
WL_SESSION uid=100 gid=100
WL_NATIVE uid=100 xdev=absent
WL_SCALE percent=100 rotate=0
WL_OUTPUT 0 x=0 w=2560 h=1440
SHELL_READY 2560x1440
EWWAYD_READY
WL_SERVICES_READY ...
P15_START attempt=1
P15_READY modules=255 epoch=2
P15_FRAME epoch=2 overlay=0 count=51 selected=0
```

`--headless` checks for `WL_NATIVE`, `SHELL_READY`, `P15_READY`/`P15_FRAME`
and exits; use the windowed launch to interact.

---

## 37.9 Testing and regression entry points

All tests copy the rootfs to a temporary directory and use QMP screenshots,
serial markers and temporary config; the published image is never modified.

```sh
# Core protocol/transport regression (wlshmtest + demo clients + XWin quadrants)
python3 -B porting.qemu/test_wayland.py --output /tmp/wayland-test

# Native session startup/markers
python3 -B porting.qemu/test_wayland_native.py --hvf --output /tmp/wayland-native

# P15 resident shell interaction
python3 -B porting.qemu/test_wayland_p15.py --hvf --output /tmp/p15-ui

# P15 mixed native/resident ownership and recovery/lock/standby
python3 -B porting.qemu/test_wayland_p15.py --hvf --mixed --output /tmp/p15-mixed
python3 -B porting.qemu/test_wayland_p15_recovery.py --hvf --output /tmp/p15-recovery

# Display matrix (100%/150%/200%, landscape/portrait, English/Chinese)
python3 -B porting.qemu/test_wayland_p30_matrix.py --hvf --output /tmp/p30-matrix

# Publish manifest and policy validation
python3 -B porting.qemu/system/test_wayland_publish.py
```

Additional P11–P30 suites (settings, terminal, files, editor/notes, daily
apps, IME, lock, touch injection, performance) live under `porting.qemu/`;
`dev-docs/Wayland-*.md` documents their acceptance history.

---

## 37.10 User guide

### 37.10.1 Starting and leaving the desktop

Boot the published Wayland image. `wlsession` automatically logs in as the
`misa` desktop user and starts `ewwayd native`; no X server is running.
The initial screen shows the wallpaper, top bar and dock. Close the QEMU
window or use the session menu to leave; the QEMU launcher's snapshot overlay
discards any test changes when the VM exits, so use a writable image for
persistent work.

### 37.10.2 Launcher and search

Open the launcher by clicking the Ewok logo / Applications in the top bar,
or press `Alt+Space` (also `Alt+P` in the launcher shortcut table). Type an
app name (`notes`, `calc`, `files`, `terminal`, `editor`, `settings`), Chinese
or Pinyin (`bij`/`biji` for Notes, `jisuanqi` for Calculator), a window name,
a theme name, a local file name (bounded scan of the user home), a command
registered by the shell, or a calculator expression such as `2+3*6`. Use
Up/Down/Tab/PageUp/PageDown to select, Enter to run, Esc to close, and
`Ctrl+P` to pin/unpin an app. Launching an already running app focuses its
existing window.

### 37.10.3 Apps and daily workflows

Available apps are defined in
[`app-registry.h`](../../system/xwin/apps/ewwayd/app-registry.h):

| App | IDs / examples | Notes |
|---|---|---|
| Notes | `org.ewokos.notes` | Markdown/plain notes, autosave, search, recent, confirmation delete; 64 notes/user, 65,535 bytes each |
| Calculator | `org.ewokos.calc` | Arithmetic, history, theme colours; copy/paste to Notes |
| Files | `org.ewokos.files` | Tree/path/list/grid, thumbnails, multi-select, drag/drop, rename/copy/move/delete, properties; bounded to user home and explicit limits |
| Terminal | `org.ewokos.terminal` | [Foot terminal](../../system/xwin/apps/foot/VT-PORT.md), native character grid, ANSI/UTF-8, tabs (up to 4 PTYs/window), selection/copy/paste, scrollback 256 lines; `Alt+Enter` opens a terminal |
| Settings | `org.ewokos.settings` | Searchable appearance/theme/wallpaper/fonts/icons/top bar/dock/workspace/layout/display/input/shortcuts/network/power/apps/plugins/session/about |
| Editor | `org.ewokos.editor` | Project tree, tabs, line numbers, syntax colouring, find/replace, undo/redo, indentation, autosave option |
| Images / Media / Calendar / Palette | `org.ewokos.images/media/calendar/palette` | Image viewer/zoom/pan, media player with seek, calendar, palette colour picker |
| Network / Browser | `org.ewokos.network/browser` | Interface/network status, local web browsing where supported |
| Activity Monitor | `org.ewokos.activity` | Process/activity tabs, pause/sort/filter/details |
| Gomoku / Gallery / Counter | `org.ewokos.gomoku/gallery/counter` | NSH-based apps; Gallery is the TSX Widget++ component gallery |
| Desktop | `org.ewokos.desktop` | Desktop panels/settings entry |

Double-click or single-click selects window focus; drag title bars to move,
drag edges to resize, use the title bar buttons to minimize/maximize/close,
and use `Alt+F4` to close the focused window. Window contents are clipped to
the window and the compositor owns all decorations and shadows.

### 37.10.4 Workspaces, overview and dock

The top bar's workspace buttons (or `Alt+PageUp`/`Alt+PageDown`) switch
workspaces; workspaces can use floating, tiled, scrolling or smart layouts.
`ewctl layout tile`/`float`, `ewctl step next|prev`, `ewctl swap left|up|right|down`
and `ewctl direction ...` operate the focused workspace. `Alt+O` (or the
Overview button) shows live window previews; click a preview to activate,
drag to move between workspaces, or press Esc to return. The dock can be
revealed with `Alt+B`/hover, pinned apps are kept across sessions, and dock
pages switch with the mouse/touch or settings. `Alt+D` shows the desktop;
`Alt+T` toggles floating; `Alt+B` reveals the dock.

### 37.10.5 Control centre, notifications and settings

Click the right side of the top bar (or `Alt+C`) to open the control centre:
dark/light/theme selection, volume and brightness (when the device reports
them; unavailable devices show an explicit reason), network, workspaces
layout, notifications, keyboard/IME, lock and standby. `Alt+N` opens the
notification list. Settings (`Ctrl+,` or `ewctl launch settings`) manages:
theme preview/apply/cancel, wallpaper, fonts, icons, top bar, dock, workspace
layout/names, display scaling/DPI, input/shortcuts, network, power, app
assignments, plugins, session and about. Theme previews are transactional:
cancel restores the previous palette and reduced-motion state.

### 37.10.6 Lock, standby and keyboard/IME

- `Ctrl+Alt+L` locks the screen; shortcuts and launcher actions are disabled
  until the password is verified; unlock returns the same windows/apps.
- `Ctrl+Alt+S` enters display standby; any key or pointer wakes it, with
  lock state preserved.
- `Ctrl+Alt+K` toggles the soft keyboard; `Ctrl+Space` switches Pinyin while
  typing in the launcher/editor; candidates are committed with Space/Enter or
  tapped; Esc cancels composition.
- The top-bar workspace buttons or `Alt+PageUp`/`Alt+PageDown` switch
  workspaces; `Alt+Tab` switches windows;
  `Alt+F1` shows the shortcut guide; `Ctrl+Alt+R` reloads configured
  shortcuts; `Ctrl+Alt+B` toggles tiled title bars; `Ctrl+Alt+D/T/H` switch
  desktop/tablet/hybrid modes.

### 37.10.7 `ewctl` commands

`ewctl` is installed as `/bin/ewctl` in the Wayland rootfs and connects to the
compositor over its own `ew_text_v1` connection:

```sh
ewctl list                         # window/workspace/pin/run state snapshot
ewctl watch                        # follow desktop state changes
ewctl launch notes                 # launch/focus an app by registry ID
ewctl focus calc
ewctl new-window terminal          # explicit new window where supported
ewctl pin notes | unpin notes
ewctl keys                         # current shortcut map
ewctl action launcher              # dispatch a named shortcut action
ewctl theme                        # current theme
ewctl theme preview forest
ewctl theme apply forest | theme cancel | theme reload
ewctl modules                      # requested/active P15 modules
ewctl module dock off | module dock on | module all on
ewctl layout smart | layout tile | float
ewctl step next | step prev
ewctl workspace 2 | move 2 | spaces 4
ewctl swap left | direction right
ewctl rename 2 Work
ewctl assign notes 1               # assign app to workspace 1 (0 clears)
```

Only registered app IDs and actions are accepted; no arbitrary command line
is passed through. Unavailable services or rejected actions return
`EWCTL ... rejected`/`no-reply` and a non-zero exit code.

### 37.10.8 Developer: writing a Wayland client

Link against `libewwl` (or use an upstream Wayland toolkit port that fits the
supported protocol subset). A minimal EwokOS client:

```c
#include <ewwl.h>
#include <stdint.h>
#include <stdlib.h>

int main(void) {
    ewwl_t *win = ewwl_open("Demo", 480, 320);
    if(!win) return 1;
    uint32_t *pixels = NULL;
    int pw = 0, ph = 0, dirty = 1;
    for(;;) {
        ewwl_event_t ev;
        int n = ewwl_poll(win, &ev);
        if(n < 0) break;
        if(n > 0) {
            if(ev.type == EWWL_RESIZE) dirty = 1;
            if(ev.type == EWWL_CLOSE) break;
        }
        if(dirty && ewwl_ready(win)) {
            int w = ewwl_width(win), h = ewwl_height(win);
            if(w != pw || h != ph) {
                free(pixels);
                pixels = malloc((size_t)w * (size_t)h * 4);
                if(!pixels) break;
                pw = w; ph = h;
            }
            for(int i = 0; i < pw * ph; i++) pixels[i] = 0xff182840u;
            if(ewwl_present(win, pixels) == 0) dirty = 0;
        }
    }
    free(pixels);
    ewwl_close(win);
    return 0;
}
```

Key rules for `ewwl` clients: pump frequently on one thread, wait for the
first `EWWL_RESIZE`/configure before presenting, keep at most one frame
outstanding, call `ewwl_present_damage()` with surface-pixel rectangles for
partial updates, use `EWWL_TEXT` (not raw keys) for text insertion, and handle
`EWWL_CLOSE`/negative poll results by closing the handle. Child/modal windows
use `ewwl_open_child()` and share the parent connection; one application
main window is normally one connection.

NSH applications target Wayland through `wlnsh` (`/apps/nsh/wlnsh path.tsx`),
which uses the same `ewwl` library and `wl_shm` surface model. Build flags in
`system/xwin/apps/nsh/Makefile` (`WAYLAND=yes NSH=yes`) produce `wlnsh` and the
P11–P30 resources.

To add a built-in desktop app, add an append-only row to
`app-registry.h`, register its executable/resources in `shell.c`, and run the
publish workflow so the manifest/policy checks include its files.

---

## 37.11 Summary and limits

Desktop 2 is now a complete native EwokOS Wayland session with:

- a standard wire-protocol server and upstream-client conformance coverage;
- an `ewwl` client library and NSH native Wayland backend;
- software composition with damage rectangles, snapshot reuse, DPI scaling,
  rotation and split logical outputs;
- a full shell: launcher/search, top bar, dock, workspaces/smart tiling,
  overview, control centre, notifications, settings, themes, lock, standby,
  capture, plugins and daily apps;
- P15 resident NSH rendering with authenticated snapshots, strict validation
  and native fallback;
- bounded resources and a setuid-minimal session model.

Limits to keep in mind:

- The protocol subset is intentionally smaller than a full Linux Wayland
  stack; GTK/Qt/toolkit ports and Linux ELF binaries are out of scope.
- Composition is CPU software rendering; no GPU Wayland/dmabuf path is
  exposed and QEMU results are not board power/performance measurements.
- On the unmodified upstream kernel, the POSIX IPC/Wayland transport and P15
  resident mailbox use userland SysV shared-memory emulation (`posix_ipc.c`
  and `resident-client.h`/`resident.c`) instead of kernel `SYS_IPC_MSG`
  mailboxes and zero-copy loans. Semantics needed by the desktop are covered
  and bounded, but kernel-level zero-copy/region/DMA features are not.
- A complete standalone Wayland toolkit stack, hardware touch calibration on
  every board and real-display hotplug are separate porting tasks;
  see the P11–P30 notes under `dev-docs/` for the exact acceptance history.
