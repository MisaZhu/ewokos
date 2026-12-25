# Ewok Wayland Desktop

> Language: **English** | [中文](README.zh.md)

![Native Wayland](https://img.shields.io/badge/Wayland-native%20server-2f6f5b?style=flat-square)
![Display](https://img.shields.io/badge/display-CPU%20software%20composition-2f6f5b?style=flat-square)
![Kernel](https://img.shields.io/badge/kernel-unmodified-2f6f5b?style=flat-square)

**A native Wayland desktop environment, built from the ground up for the EwokOS microkernel.**

Ewok Wayland Desktop replaces the X-style session with a real Wayland compositor (`ewwayd`), a native client library (`ewwl`), a complete desktop shell and a polished set of everyday applications. It runs on EwokOS without an X server, without a Linux userspace and without modifying the kernel. It boots straight into a Wayland session on QEMU AArch64, speaks the Wayland wire protocol to upstream `libwayland-client`, and renders windows, panels, dialogs and the cursor with a portable CPU software compositor.

[Highlights](#highlights) · [Architecture](#architecture) · [How it works](#how-it-works) · [Quick start](#quick-start) · [Screenshots](#screenshots) · [User guide](#user-guide) · [Developer guide](#for-developers) · [Testing](#testing) · [Scope and limits](#scope-and-limits)

![Ewok Wayland Desktop running in QEMU](images/desktop-home.jpg)

*Ewok Wayland Desktop in QEMU — AArch64, 2560×1440, CPU software compositing, running as the `misa` desktop user.*

---

## Highlights

- **A real Wayland server, not a private protocol.** `ewwayd` implements the standard object model — `wl_display`, `wl_registry`, `wl_compositor`, `wl_shm`, `xdg_wm_base`, `wl_output`, `wl_seat` and `wl_data_device_manager` — together with EwokOS desktop extensions. An upstream `libwayland-client` 1.23.1 conformance probe is built and exercised against it.
- **A direct display path.** In native mode `ewwayd` drives `/dev/displayman` → `displayd` → `fbdisplayd` → `ramfb` directly. No `xserverd`, `xwm` or `/dev/x` is involved.
- **Efficient software composition.** A CPU rasteriser combines the scene using damage rectangles, snapshot reuse, per-output 100% / 150% / 200% scaling, rotation and split logical outputs.
- **A complete desktop shell.** Launcher and search, top bar, dock, dynamic workspaces with floating / tiled / scrolling / smart layouts, overview, control centre, notifications, settings, themes, lock screen, display standby, clipboard and drag-and-drop.
- **Native and NSH applications side by side.** Daily apps — Notes, Calculator, Files, Terminal, Editor, Images, Media, Calendar, Palette, Network, Browser and Activity Monitor — run alongside NSH/TSX apps through `wlnsh` and a Widget++ component gallery.
- **Resident NSH shell with strict validation.** An optional worker renders the shell interface into declarative draw records. The compositor validates every record, keeps hit-testing and input handling, and falls back to its native panel if the worker fails.
- **Secure and bounded by design.** `wlsession` is the only setuid boundary and drops to the desktop user before launching the compositor. Client tables, buffers, pools and session memory have fixed limits, so a stalled or malformed client cannot take down the desktop.
- **Kernel untouched.** Ewok Wayland Desktop runs on the unmodified upstream EwokOS kernel. The POSIX IPC support its transport needs is implemented in userland (`posix_ipc.c`, `resident-client.h` / `resident.c`), leaving `kernel/` unchanged.

---

## Architecture

![Ewok Wayland Desktop architecture diagram](images/architecture.svg)

Ewok Wayland Desktop is deliberately a small, layered system:

| Layer | Role |
|---|---|
| **Clients** | `ewwl` applications, `wlnsh` (NSH/TSX on Wayland), daily apps, `ewctl` and the upstream `libwayland-client` conformance probe |
| **Wire protocol** | Wayland word-stream framing over `AF_UNIX /tmp/wayland-0`, with `SCM_RIGHTS` file-descriptor passing |
| **`ewwayd`** | A single compositor process and non-blocking event loop: protocol dispatch, scene and composition, window management, shell, input, resident-shell validation and display presentation |
| **Resources and devices** | `displayd` / `fbdisplayd` / `ramfb`, evdev input drivers, display and input devices, and the optional `wlnsh --resident` worker |

### Session and privilege model

![Session model and security boundary](images/session.svg)

The native Wayland profile does **not** start the X stack. `porting.qemu/system/etc/wayland/init.rd` starts the base device services and then `/bin/wlsession`:

1. `wlsession` is the single setuid entry point. It resolves the `misa` desktop account (uid 100), drops group and user privileges, and exports `HOME`, `USER` and `WAYLAND_DISPLAY=/tmp/wayland-0`.
2. It execs `/apps/ewwayd/ewwayd native`.
3. `ewwayd` refuses to start in native mode unless it is running as the session user and `/dev/x` is absent — ensuring the Wayland session owns the physical display and cannot accidentally coexist with an X server.
4. Clients connect as ordinary unprivileged processes over `/tmp/wayland-0`.

### Source map

| Area | Where to look |
|---|---|
| Compositor, protocol server, shell, window manager | [`system/xwin/apps/ewwayd/`](../../system/xwin/apps/ewwayd/) |
| Wire framing, object dispatch, queues | [`wire.h`](../../system/xwin/apps/ewwayd/wire.h), [`server.h`](../../system/xwin/apps/ewwayd/server.h), [`server.c`](../../system/xwin/apps/ewwayd/server.c), [`state.h`](../../system/xwin/apps/ewwayd/state.h) |
| Scene, snapshots, composition | [`scene.c`](../../system/xwin/apps/ewwayd/scene.c), [`snapshot-cache.h`](../../system/xwin/apps/ewwayd/snapshot-cache.h), [`wm.c`](../../system/xwin/apps/ewwayd/wm.c), [`layout.c`](../../system/xwin/apps/ewwayd/layout.c) |
| Shell, panels, launcher, app registry | [`shell.c`](../../system/xwin/apps/ewwayd/shell.c), [`panel.c`](../../system/xwin/apps/ewwayd/panel.c), [`desktop.c`](../../system/xwin/apps/ewwayd/desktop.c), [`app-registry.h`](../../system/xwin/apps/ewwayd/app-registry.h) |
| Resident NSH shell and validation | [`resident.c`](../../system/xwin/apps/ewwayd/resident.c), [`resident-client.h`](../../system/xwin/apps/ewwayd/resident-client.h), [`resident-api.h`](../../system/xwin/apps/ewwayd/resident-api.h) |
| Input, touch, IME, lock, standby | [`input.c`](../../system/xwin/apps/ewwayd/input.c), [`touch.c`](../../system/xwin/apps/ewwayd/touch.c), [`lock.c`](../../system/xwin/apps/ewwayd/lock.c) |
| Native display backend | [`native.c`](../../system/xwin/apps/ewwayd/native.c), [`services.c`](../../system/xwin/apps/ewwayd/services.c) |
| Session launcher and control CLI | [`wlsession.c`](../../system/xwin/apps/ewwayd/wlsession.c), [`ewctl.c`](../../system/xwin/apps/ewwayd/ewctl.c), [`desktop-client.h`](../../system/xwin/apps/ewwayd/desktop-client.h) |
| Client library and Wayland apps | [`system/xwin/libs/ewwl/`](../../system/xwin/libs/ewwl/), [`system/xwin/apps/nsh/wayland.c`](../../system/xwin/apps/nsh/wayland.c) |
| Build, publish and QEMU launcher | [`porting.qemu/system/wayland_publish.py`](../../porting.qemu/system/wayland_publish.py), [`porting.qemu/run_wayland_desktop.py`](../../porting.qemu/run_wayland_desktop.py) |
| Kernel-compatible POSIX IPC in userland | [`posix_ipc.c`](../../system/basic/libc/libewoksys/ewoksys/src/posix_ipc.c), [`proc.c`](../../system/basic/libc/libewoksys/ewoksys/src/proc.c) |

For the complete technical reference and acceptance history, see [Wiki chapter 37 — Native Wayland on EwokOS](../wiki/37-wayland.md).

---

## How it works

### 1. Wayland wire protocol and object graph

![Wayland wire framing and object graph](images/protocol.svg)

Requests and events use standard Wayland word-stream framing: a connection-local 32-bit `object_id`, a packed `size_words << 16 | opcode` word, and typed arguments. File descriptors — shared-memory pool fds, for example — travel out of band via `SCM_RIGHTS`. The server uses non-blocking `recvmsg`/`sendmsg`, checks message length, interface and opcode before dispatch, and isolates malformed or unresponsive clients.

Alongside the standard globals, Ewok Wayland Desktop defines four desktop extensions:

- `ew_window_v1` — window role, state, bounds and workspace metadata;
- `ew_text_v1` — text/IME commit, pre-edit and candidate lists;
- `ew_input_v1` — keyboard mode and soft-keyboard hints;
- `ew_gesture_v1` — touch gestures and edge navigation.

### 2. Shared memory, damage and the frame pipeline

![Frame pipeline](images/pipeline.svg)

Clients allocate pixels in `wl_shm` pools and submit them to surfaces as buffers. Composition stays efficient even in software:

- on commit, a client reports up to 16 damage rectangles; frame completion is signalled with `wl_callback.done` and buffer reuse with `wl_buffer.release`;
- unchanged surfaces reuse a cached snapshot instead of being copied or re-rasterised every frame;
- the compositor repaints only dirty regions within a 16 ms frame budget — client windows, decorations, panels, popups and cursor are assembled into the scene;
- the scene is scaled, rotated and split per logical output, then submitted damage-aware to `/dev/displayman` and on through `displayd`, `fbdisplayd` and `ramfb`.

### 3. Desktop shell, windows and resident NSH shell

`ewwayd` owns the desktop shell: a top bar with workspace switcher and layout indicator, a dock, launcher and search, notifications, control centre, settings pages, and an overview with live window previews. Window management supports floating, tiled, scrolling and smart layouts, focus cycling, tabs, moving windows between workspaces, and minimise/maximise/close from compositor-drawn title bars.

The **resident NSH shell** is an optional optimisation that combines native performance with the NSH component model. The compositor publishes a desktop snapshot, and the `wlnsh --resident` worker renders the interface modules into declarative draw records (up to 384). Every record is checked against the module mask, bounds and kind, and authenticated against the worker's PID/UUID before composition. Input, hit-testing, focus and workspace state always remain in `ewwayd`. If the worker misses its 4-second deadline it is retried at 250/500 ms intervals; three failures switch the shell to its native panel, and 60 seconds of stable operation resets the failure count.

### 4. Input, IME, touch, lock and standby

- Keyboard and pointer events arrive from evdev drivers through the compositor; the seat exposes `wl_keyboard`, `wl_pointer` and `wl_touch`, with keymap and modifier tracking.
- Text input supports Unicode, Pinyin composition, candidate selection and an on-screen keyboard (`Ctrl+Space` toggles Pinyin in text fields; `Ctrl+Alt+K` toggles the soft keyboard).
- Touch supports taps, drag, scroll, long-press and edge gestures through `ew_gesture_v1`; touch-target size and large controls are adjustable in Settings.
- `Ctrl+Alt+L` locks the screen. While locked, shortcuts and launcher actions are disabled until the desktop password is verified; unlocking restores the same windows. `Ctrl+Alt+S` enters display standby; any key or pointer wakes it and preserves the lock state.

### 5. Running on an unmodified kernel

Ewok Wayland Desktop does **not** change `kernel/` or `porting.qemu/kernel/`. The upstream kernel provides its existing IPC, shared memory, process and interrupt primitives, and the Wayland session adapts to them in userland:

- [`posix_ipc.c`](../../system/basic/libc/libewoksys/ewoksys/src/posix_ipc.c) contains a SysV shared-memory implementation of the POSIX IPC subset Wayland needs — `AF_UNIX` sockets and `socketpair`, `memfd`, `ftruncate`, `mmap`/`munmap`, `SCM_RIGHTS` descriptor passing, and fork re-attachment with a parent/child handshake;
- [`resident-client.h`](../../system/xwin/apps/ewwayd/resident-client.h) and [`resident.c`](../../system/xwin/apps/ewwayd/resident.c) implement the resident-shell mailbox directly at the application layer using keyed shared memory, PID/UUID authentication and polling;
- no separate compatibility source files are added: the changes live in the existing compositor/resident files and the existing libc POSIX IPC implementation.

This keeps the kernel tree clean and the branch easy to review. The trade-off is described under [Scope and limits](#scope-and-limits): kernel-level zero-copy memory loans and message mailboxes are not available on this branch, but the desktop semantics they carried are covered in bounded userland form.

---

## Quick start

### Prerequisites

- AArch64 bare-metal cross toolchain (`aarch64-none-elf-gcc` / `ld`)
- `qemu-system-aarch64`
- `mke2fs`, `debugfs` and `e2fsck` from e2fsprogs
- Initialized `projects` and `hardwares` submodules
- On macOS Apple Silicon, HVF (`--hvf`) is recommended; other hosts can use TCG

### Build the kernel and desktop image

From the repository root:

```sh
# 1. Kernel (unchanged upstream kernel)
make -C porting.qemu/kernel ARCH=aarch64 PAGE_SIZE=16k QEMU_MEM=1024 -j4

# 2. Userland, X/Wayland libraries, NSH and applications
make -C porting.qemu/system ARCH=aarch64 x NSH=yes WAYLAND=yes -j4

# 3. Build and publish the native Wayland image
make -C porting.qemu/system ARCH=aarch64 FS=ext3 \
  NSH=yes WAYLAND=yes wayland-sd

# Optional: verify the published image and manifest
make -C porting.qemu/system ARCH=aarch64 wayland-verify
```

The publish step accepts the desktop option switches defined in `porting.qemu/system/Makefile`. Enable the complete desktop profile — daily apps, display scaling, resident shell, extended input and shortcuts — when building an image that matches every feature in this guide.

The build publishes atomically under `porting.qemu/system/.wayland-aarch64/`, pointing `root_aarch64_wayland.img`, `build_aarch64_wayland/` and `wayland_aarch64.manifest.json` at the current release. `wayland-sd` produces the ext3 image; `wayland-update`, `wayland-rollback` and `wayland-prune` manage published releases.

### Run in QEMU

```sh
python3 porting.qemu/run_wayland_desktop.py --hvf
# on non-HVF hosts:
python3 porting.qemu/run_wayland_desktop.py
```

The launcher attaches an ephemeral copy-on-write overlay (`snapshot=on`), so the published image is never modified. Useful options:

| Option | Meaning |
|---|---|
| `--kernel PATH` | Kernel image (default `porting.qemu/kernel/kernel8.img`) |
| `--image PATH` | Wayland root image (default `porting.qemu/system/root_aarch64_wayland.img`) |
| `--hvf` | Use Apple Silicon HVF instead of TCG |
| `--headless` | Wait for startup markers, then exit |
| `--timeout SEC` | Timeout for `--headless` (default 120) |

A healthy boot reports these markers on the serial console:

```text
WL_SESSION uid=100 gid=100
WL_NATIVE uid=100 xdev=absent
WL_SCALE percent=100 rotate=0
WL_OUTPUT 0 x=0 w=2560 h=1440
SHELL_READY 2560x1440
EWWAYD_READY
WL_SERVICES_READY ...
```

The QEMU window opens directly on the Ewok Wayland Desktop home screen. Because the launcher uses a snapshot overlay, changes made during a run are discarded when QEMU exits; use a writable image for persistent work.

---

## Screenshots

<table>
<tr>
<td width="50%"><img src="images/launcher.jpg" alt="Ewok Wayland Desktop launcher with search and terminal entry"><br><b>Launcher &amp; search</b> — apps, files, calculator expressions and commands in one search box</td>
<td width="50%"><img src="images/tiling.jpg" alt="Terminal and Editor tiled side by side"><br><b>Smart tiling</b> — the bundled Foot terminal and Editor side by side, with compositor-drawn decorations</td>
</tr>
<tr>
<td width="50%"><img src="images/overview.jpg" alt="Overview with live window previews and workspace strip"><br><b>Overview</b> — live window previews, workspace switching and window activation</td>
<td width="50%"><img src="images/control-center.jpg" alt="Control centre panel with theme, mode, volume, brightness and session actions"><br><b>Control centre</b> — theme, hybrid/desktop/tablet modes, notifications, lock, sleep and settings</td>
</tr>
<tr>
<td width="50%"><img src="images/appearance.jpg" alt="Appearance settings with theme cards and wallpaper options"><br><b>Appearance</b> — built-in themes, wallpaper, icons, font weight and TOML theme import</td>
<td width="50%"><img src="images/display-scaling.jpg" alt="Display and fonts settings with scale, text size and touch-target controls"><br><b>Display &amp; fonts</b> — 100/150/200% scale, text size, touch targets and large controls</td>
</tr>
<tr>
<td width="50%"><img src="images/editor.jpg" alt="Editor with project tree, tabs, syntax colouring and find/replace"><br><b>Editor</b> — project tree, tabs, find/replace, undo/redo and syntax colouring</td>
<td width="50%"><img src="images/notes-ime.jpg" alt="Notes application with Pinyin input mode"><br><b>Notes &amp; Pinyin IME</b> — autosaving notes with Chinese/Pinyin text input</td>
</tr>
<tr>
<td width="50%"><img src="images/activity.jpg" alt="Activity Monitor showing processes and a per-process detail panel"><br><b>Activity Monitor</b> — process CPU, memory, thread and network views with per-process details</td>
<td width="50%"><img src="images/desktop-home.jpg" alt="Ewok Wayland Desktop home screen"><br><b>Home</b> — forest wallpaper, workspace switcher, clock, control icons and dock</td>
</tr>
</table>

All screenshots come directly from Ewok Wayland Desktop running in QEMU (2560×1440) on EwokOS AArch64.

---

## User guide

### Starting and leaving the desktop

Boot the published Wayland image. `wlsession` automatically enters as the `misa` desktop user and starts `ewwayd native` — no login prompt and no X server. The home screen displays the wallpaper, top bar and dock. Close the QEMU window or use the session menu to leave.

### Desktop at a glance

- **Top bar (left to right):** Ewok launcher button, workspace buttons (`1 2 3 4`), layout indicator (`Smart`, `Tile`, `Floating`, `Scroll`), clock, status and overview controls, control-centre icon, keyboard/IME indicator (`ABC` / `Keyboard`) and notification/session icons.
- **Dock:** pinned and running apps along the bottom; hover over it or press `Alt+B` to reveal it. Additional pages appear when more apps are pinned.
- **Workspaces:** four dynamic workspaces by default; switch by clicking the numbers or pressing `Alt+PageUp` / `Alt+PageDown`.

### Launcher and search

Open the launcher from the Ewok logo / Applications button, or press `Alt+Space` (`Alt+P` also works with the default keymap).

One search box finds:

- application names — `notes`, `calc`, `files`, `terminal`, `editor`, `settings`, `activity`, `gomoku`;
- Chinese names or Pinyin — e.g. `biji` for Notes, `jisuanqi` for Calculator;
- open windows and theme names;
- local files in the user's home directory (bounded scan);
- calculator expressions such as `2+3*6`.

Keyboard controls in the launcher: `Up` / `Down` / `Tab` / `PageUp` / `PageDown` to select, `Enter` to run, `Esc` to close, and `Ctrl+P` to pin or unpin the selected app. Launching an app that is already running focuses its existing window. The search box also surfaces actions such as **New Terminal** and **Unpin**.

### Windows, workspaces and layouts

- Click a window to focus it; drag its title bar to move it, or drag edges and corners to resize.
- Title-bar buttons minimise, maximise and close the window; `Alt+F4` closes the focused window.
- `Alt+Tab` cycles windows, `Alt+T` toggles floating mode on the focused window, and `Alt+D` shows the desktop.
- Each workspace can use a **floating**, **tile**, **scroll** or **smart** layout. Change the policy from the top-bar layout indicator or with `ewctl layout <mode>`.
- The top-bar launcher and workspace buttons remain available while windows are tiled; the compositor owns all decorations, shadows and clipping.
- In smart or tiled layouts, `Alt+Minus` / `Alt+Equal` move the divider left or right, `Alt+Shift+Enter` opens a new terminal, and `Ctrl+Alt+B` shows or hides tiled title bars.

### Overview

Press `Alt+O` or click the overview button in the top bar. The overview shows live previews of open windows grouped by workspace, a workspace strip along the bottom, and a **Close** action. Click a preview to focus that window, drag a preview to move it to another workspace, and press `Esc` to return.

### Applications

| Application | What it does |
|---|---|
| **Notes** | Markdown and plain-text notes with autosave, search, recent list and delete confirmation (up to 64 notes per user, 65,535 bytes each) |
| **Calculator** | Arithmetic, history and theme-aware colours; copy/paste with Notes |
| **Files** | Tree, path, list and grid views, thumbnails, multi-select, drag-and-drop, rename/copy/move/delete and properties — bounded to the user's home directory |
| **Terminal** | The bundled **Foot** terminal: native character grid, ANSI/UTF-8, tabs (up to four PTYs per window), selection/copy/paste and 256-line scrollback |
| **Editor** | Project tree, tabs, line numbers, syntax colouring, find/replace, undo/redo and an autosave option |
| **Images / Media** | Image viewer with zoom and pan; media player with seek |
| **Calendar** | Calendar and daily planning views |
| **Palette** | Colour picker and palette tools |
| **Network / Browser** | Network status and a local-purpose browser where supported |
| **Activity Monitor** | Process list with CPU, memory, network and detail panel; resident `wlnsh` workers appear here |
| **Gomoku / Gallery / Counter** | NSH/TSX applications running through `wlnsh` on Wayland; Gallery showcases Widget++ components |
| **Settings** | Theme, wallpaper, fonts, display, workspace, input, shortcuts, network, power, apps, plugins and session settings |

### Control centre, notifications and settings

Click the right side of the top bar or press `Alt+C` to open the **Control centre**:

- dark/light theme switch and device mode (`Hybrid`, `Desktop`, `Tablet`);
- volume and brightness controls — when the relevant device service is unavailable, an explicit **Unavailable** state is shown instead of a dead slider;
- notifications list (also opened with `Alt+N`);
- **Settings**, **Sleep** and **Lock** shortcuts.

Open **Settings** from the launcher, the control centre or with `ewctl launch settings`. Pages include:

- **Appearance** — theme cards, wallpaper (Endor, Dawn, Solid), neutral or accent icons, font weight, style reset, and TOML theme import from `~/.config/ewdesktop/colors.toml`. Theme previews are transactional: **Cancel** restores the previous palette and reduced-motion state, **Apply** commits the preview, and **Reload** re-reads the active theme.
- **Display and fonts** — 100% / 150% / 200% scaling, 90%–130% text size, touch targets and large controls. Changes take effect on the next Wayland login.
- **Desktop / Workspaces** — layout policy per workspace, workspace names and count, and app-to-workspace assignments.
- **Input / Shortcuts** — keyboard, pointer and touch settings, a shortcut editor backed by `keyboard.json`, and the shortcut guide.
- **Network / Power and sound / Applications / Plugins / About** — network interfaces, power and audio status, app assignments, plugin state and session information.

### Keyboard shortcuts

| Shortcut | Action |
|---|---|
| `Alt+Space` (or `Alt+P`) | Open launcher / command search |
| `Alt+Enter` | Open terminal |
| `Alt+Shift+Enter` | New terminal window |
| `Alt+E` | Open editor |
| `Alt+O` | Overview |
| `Alt+C` | Control centre |
| `Alt+N` | Notifications |
| `Alt+B` | Reveal dock |
| `Alt+D` | Show desktop |
| `Alt+T` | Toggle floating on the focused window |
| `Alt+I` | Smart tiling |
| `Alt+Tab` | Cycle windows |
| `Alt+F4` | Close the focused window |
| `Alt+PageUp` / `Alt+PageDown` | Previous / next workspace |
| `Alt+Minus` / `Alt+Equal` | Move divider left / right |
| `Alt+F1` | Shortcut guide |
| `Ctrl+Alt+B` | Toggle tiled title bars |
| `Ctrl+Alt+D` / `T` / `H` | Desktop / tablet / hybrid mode |
| `Ctrl+Alt+K` | Toggle soft keyboard |
| `Ctrl+Space` | Toggle Pinyin IME in text fields |
| `Ctrl+Alt+L` | Lock screen |
| `Ctrl+Alt+S` | Display standby |
| `Ctrl+Alt+R` | Reload shortcuts from `keyboard.json` |

Regular shortcuts can be remapped in **Settings → Shortcuts** or by editing the keyboard configuration file. `Ctrl+Alt+L` and `Ctrl+Alt+S` are secure keys and remain reserved.

### Lock screen, standby and IME

- **Lock (`Ctrl+Alt+L`):** the lock screen disables launcher actions and shortcuts until the desktop password is verified. Unlocking returns to the same windows and apps.
- **Standby (`Ctrl+Alt+S`):** turns off the display. Any key or pointer wakes it while preserving the lock state.
- **Pinyin input (`Ctrl+Space`):** while typing in the launcher, Notes, Editor or any other text-capable app, type Pinyin letters (for example `nihao`) to bring up the candidate panel. `Space` or `Enter` commits, `Esc` cancels the composition, digits `1`–`6` choose a candidate, and the `<` / `>` controls (or `-` / `=`) page through candidates. The top bar shows `ABC` / `Keyboard`.
- **Soft keyboard (`Ctrl+Alt+K`):** displays an on-screen keyboard for touch-only devices.

### `ewctl` — desktop control CLI

`/bin/ewctl` talks to the compositor over its own client connection. It accepts only registered app IDs and actions — never arbitrary command lines.

```sh
ewctl list                         # window / workspace / pin / running state snapshot
ewctl watch                        # follow desktop state changes

ewctl launch notes                 # launch or focus a registered app
ewctl focus calc
ewctl new-window terminal          # explicit new window where supported
ewctl pin notes | unpin notes

ewctl keys                         # current shortcut map
ewctl action launcher              # dispatch a named shortcut action

ewctl theme                        # show current theme
ewctl theme preview forest         # preview a theme
ewctl theme apply forest           # commit a theme
ewctl theme cancel | theme reload

ewctl modules                      # requested / active resident shell modules
ewctl module dock off              # bar|dock|spaces|launcher|overview|control|notices|osd|all
ewctl module all on

ewctl layout                       # list workspaces and their layouts
ewctl layout smart                 # floating|tile|scroll|smart
ewctl float
ewctl step next | step prev

ewctl workspace 2                  # switch workspace
ewctl move 2                       # move focused window to workspace 2
ewctl spaces 4                     # number of workspaces
ewctl swap left | direction right
ewctl rename 2 Work                # rename workspace 2
ewctl assign notes 1               # assign app home to workspace 1 (0 clears)
```

Valid theme names include `default`, `endor`, `dark`, `contrast`, `forest`, `tokyo`, `mocha`, `gruvbox`, `nord` and `custom`. Actions print `EWCTL ... accepted` or `rejected`; unavailable services return a non-zero status.

---

## For developers

### Writing a client with `ewwl`

Link against [`system/xwin/libs/ewwl/`](../../system/xwin/libs/ewwl/). A minimal window:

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

Client rules:

- pump events and rendering on one thread;
- wait for the first `EWWL_RESIZE` / configure before presenting;
- keep at most one frame outstanding;
- use `ewwl_present_damage()` with surface-pixel rectangles for partial updates;
- consume `EWWL_TEXT` for text insertion rather than raw key codes;
- handle `EWWL_CLOSE` and negative poll results by closing the handle;
- for child or modal windows, use `ewwl_open_child()` to share the parent connection.

### NSH / TSX apps on Wayland

NSH applications run on Wayland through the `wlnsh` backend:

```sh
/apps/nsh/wlnsh /apps/gomoku/res/App.tsx
```

`wlnsh` uses the same `ewwl` library and `wl_shm` surface model as native daily apps. Build it with `WAYLAND=yes NSH=yes` in `system/xwin/apps/nsh/Makefile`. The compositor can launch and focus NSH apps through the same app registry, and the resident worker is the optional fast path for shell UI modules.

### Adding a built-in desktop app

1. Add an append-only row to [`app-registry.h`](../../system/xwin/apps/ewwayd/app-registry.h) (key, titles, badge, colour, executable/resource, default dock offset, new-window support and initial window size).
2. Wire its executable and resources in [`shell.c`](../../system/xwin/apps/ewwayd/shell.c).
3. Run `wayland-sd` and `wayland-verify` so the manifest and policy checks include the new files.

### Directory cheat sheet

| Path | Contents |
|---|---|
| `system/xwin/apps/ewwayd/` | Compositor, shell, panels, scene, input, resident shell, `wlsession` and `ewctl` |
| `system/xwin/libs/ewwl/` | Client library, header, daily apps and palette |
| `system/xwin/apps/nsh/` | NSH, `wayland.c` and TSX resources |
| `system/xwin/apps/foot/` | Foot terminal port used by the Terminal app |
| `porting.qemu/system/etc/wayland/` | Native Wayland init profile |
| `porting.qemu/run_wayland_desktop.py` | QEMU launcher |
| `porting.qemu/system/wayland_publish.py` | Release staging, manifests and rollback |
| `docs/wiki/37-wayland.md` | Full architecture and user guide chapter |
| `dev-docs/Wayland-*.md` | Design notes and acceptance history |

---

## Testing

All tests copy the rootfs to a temporary directory and drive QEMU through QMP screenshots, serial markers and temporary configuration; the published image is never modified.

```sh
# Core Wayland protocol, transport and wl_shm regression
python3 -B porting.qemu/test_wayland.py --output /tmp/wayland-test

# Native session startup markers
python3 -B porting.qemu/test_wayland_native.py --hvf --output /tmp/wayland-native

# Publish manifest and policy validation
python3 -B porting.qemu/system/test_wayland_publish.py
```

Additional suites for shell interaction, resident-shell recovery, lock and standby, display scaling, touch, IME and daily applications live under `porting.qemu/test_wayland_*.py`; they accept `--hvf --output <dir>` in the same way. Upstream client conformance lives under [`system/xwin/apps/ewwayd/tests/`](../../system/xwin/apps/ewwayd/tests/): that directory builds `libwayland-client` 1.23.1 for EwokOS and runs the conformance probe against `ewwayd`.

---

## Scope and limits

Ewok Wayland Desktop is a Wayland **protocol server and desktop environment**, not a Linux userspace distribution. Keep these boundaries in mind:

- **Protocol subset, not every toolkit:** the standard Wayland core plus EwokOS desktop extensions is covered. Linux ELF binaries, GTK, Qt, a full `libwayland` toolkit and GPU Wayland protocols such as `linux-dmabuf` are out of scope.
- **CPU software composition:** rendering uses portable software composition; this branch has no GPU Wayland/dmabuf path, and QEMU results are not board power or performance measurements.
- **Unmodified kernel:** because `kernel/` is untouched, POSIX IPC for the Wayland transport and the resident-shell mailbox use bounded userland SysV shared-memory emulation (`posix_ipc.c` and `resident-client.h` / `resident.c`). Kernel-level message mailboxes, zero-copy loans, regions and DMA pinning are not part of this branch. The desktop semantics are preserved, not the kernel fast path.
- **Unavailable devices are explicit:** volume or brightness controls whose device service is missing show `Unavailable` rather than pretending to work. Hardware touch calibration on every board and real-display hotplug remain separate porting work.
- **Ephemeral QEMU runs:** `run_wayland_desktop.py` uses a snapshot overlay; use a writable image for persistent settings and files.

---

## Further reading

- [Wiki chapter 37 — Native Wayland on EwokOS](../wiki/37-wayland.md) ([中文](../wiki/37-wayland.zh.md)) — architecture, protocol, resident shell and acceptance reference
- [EwokOS root README](../../README.md) ([中文](../../README.zh.md))
- `dev-docs/Wayland-*.md` — design notes and feature acceptance history
- [Upstream Wayland client conformance](../../system/xwin/apps/ewwayd/tests/README.md)

---

*Ewok Wayland Desktop is part of the [EwokOS](https://github.com/MisaZhu/ewokos) project. Contributions, bug reports and board bring-up findings are welcome.*
