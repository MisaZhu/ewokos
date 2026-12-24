# libewwl

Small C client for the EwokOS Wayland compositor. Each handle represents
one xdg_toplevel. A main window and its children share an AF_UNIX connection.
The library speaks the v1 registry, wl_shm, xdg-shell and seat wire protocols
used by P3. It requires the memfd and SCM_RIGHTS kernel support and the
matching socket SDK. The old SysV compatibility endpoint is unsupported.

## Build and link

The XWin build with WAYLAND=yes stages include/ewwl.h, lib/libewwl.a and
rootfs/apps/palette/palette. For a standalone build with a complete SDK,
run from this directory with the cross compiler on PATH.

```sh
make ARCH=aarch64 HW=virt BUILD_DIR="$SDK" probes
python3 -B test_palette.py
```

The test requires a built porting.qemu native Wayland image and kernel.
Use --repo to select a separate checkout. The harness starts the unchanged
compositor under the usual desktop account in a temporary image, verifies
two frames, clipboard round-trip and a fresh connection, then checks pixels
after keyboard input, pointer selection, resize and close. The probe replaces
the launcher target only inside that temporary image.

Include <ewwl.h> and link application objects before
`-L$(BUILD_DIR)/lib -lewwl -lsocket $(EWOK_LIBC)`. No X library is needed.
Palette is a complete example. Click a tile or type 1 through 6 to copy a
hexadecimal color to the shared text clipboard. Escape closes the window.
Run palette --test in an existing native session to exercise frame reuse and
clipboard round-trip. This test overwrites the text clipboard.

## Event loop

* Call ewwl_open with a short title (up to 63 bytes) and initial dimensions
  of 1 through 4096 per side (at most 16 MiB of XRGB pixels). Connect is synchronous. Initialization, input,
  ping replies, configuration and rendering are driven by ewwl_poll.
* Pump the handle frequently on one thread, even if nothing needs drawing.
  Poll processes a bounded batch with nonblocking socket calls. A result of
  zero means no application event is available yet. A negative result is
  fatal. Stop polling on EWWL_CLOSE and call ewwl_close on every exit path.
* Mark the scene dirty on EWWL_RESIZE, including the first configure. Use
  the latest width and height when ewwl_ready is true. Pass a tightly packed
  width × height XRGB8888 image to ewwl_present. It copies the pixels before
  returning. Keep the dirty flag when busy. One frame can be outstanding.
  EWWL_FRAME waits for buffer release, callback completion and object ID
  retirement. The shared mapping is reused until the size changes.
* EWWL_KEY reports physical evdev codes for shortcuts. Insert printable
  characters only from EWWL_TEXT, emitted once on a US-layout key press or
  a shell IME commit. Use EWWL_PREEDIT for composition feedback. The adapter
  assumes P3's fixed US keymap and modifier layout. No key repeat is generated.
  Pointer positions are surface-local. EWWL_AXIS uses signed x and y deltas.
* Clipboard access uses the optional ew_text_v1 extension, shared with Notes.
  A focused client can queue up to 2047 UTF-8 bytes via ewwl_copy or request
  EWWL_PASTE via ewwl_paste. Keep pumping to deliver queued requests. This
  extension is separate from wl_data_device MIME negotiation.

## Multiple windows

After the first EWWL_RESIZE, call
`ewwl_open_child(parent, "Inspector", 360, 280, 0)` to create a window
sharing the parent's socket and registry. Pass 1 for a modal dialog.
This API requires the native P6 compositor's ew_window_v1 global. It
returns NULL if unsupported or the twelve-window local limit is reached.
Calling `ewwl_open` again creates another independent connection.

Pump every live handle on one thread and pass all handles to `ewwl_wait`.
It deduplicates sockets. Each window receives its own queued events and
owns one outstanding frame at most. A stalled window can queue up to 128
events before it fails. Stop submitting on failure and call `ewwl_close`
for that handle. A socket error affects all windows on that connection.
Closing one window releases its Wayland objects. Only the final close
releases the socket.

Use `ewwl_title`, `ewwl_set_mode` and `ewwl_activate` after configuration.
Read `ewwl_mode` on EWWL_STATE or EWWL_RESIZE. State requests are
asynchronous. See windows_test.c for the event loop, modal routing and
resize checks. Run `make ... probes` as above and
`python3 -B porting.qemu/test_wayland_runtime.py --windows` at the
repository root with a native P6 QEMU image.
