# Native Shell on EwokOS

This AArch64 port runs the [Native Shell](https://nsh.dev/) reactive graph
and a Rust adaptation of the counter example in one native xserverd window.
The application uses a small local View/Text API and percentage layout.
It cannot run arbitrary upstream Rust applications, TSX or QuickJS packages.

## Build and run

From the repository root, put the EwokOS AArch64 cross tools
(`aarch64-none-elf-*`) and Rust with edition 2024 support on PATH.
The tested versions are GCC 14.2.1 and Rust 1.96.0.

```sh
rustup target add aarch64-unknown-none
make -C porting.qemu/kernel QEMU_MEM=1024
make -C porting.qemu/system x NSH=yes
```

Use a clean build when changing the kernel memory size. The X build puts
`apps/nsh/nsh` and its icon under `porting.qemu/system/build_aarch64`.
NSH is opt-in so regular X builds do not require Rust. In a running EwokOS
X session, open nsh from xapps or run `/apps/nsh/nsh` in xterm.

Click +1 or -1 to update the count and the five most recent values.
Space, Enter and + increment. The minus key decrements. Reset or R clears
the count and history. Escape closes the window.

## Rendering and IPC

The libx event loop dispatches clicks and keyboard events to Rust.
Signal effects invalidate the window once per batch. On repaint the Rust
view tree issues drawing calls into the current libx canvas and refreshes
its hit regions. The canvas is borrowed only for that frame.

libx handles shared window buffers and presentation through /dev/x. The
default desktop uses asynchronous delivery. With fps_async disabled,
libx negotiates IPC_IO_FRAME and waits for PX_PRESENT when available.
The normal application honors the existing libx fallback policy.

## Verification

With qemu-system-aarch64 and mke2fs on PATH, run both modes after building.
The tests use disposable copies of the root filesystem and no networking.

```sh
python3 porting.qemu/test_nsh.py
python3 porting.qemu/test_nsh.py --sync
```

The guest runs `/apps/nsh/nsh --smoke` and dispatches a click and reset
through libx. It compares canvas hashes before and after each action.
The runner checks the reported presentation mode, frame capability,
smoke result and IPC resource audit. This check covers the client canvas.
Inspect the desktop separately for composition and input-device behavior.

See [upstream sources and Rust tests](rust/UPSTREAM.md). The launcher icon
comes from [website/public/apple-touch-icon.png](https://github.com/longbridge/nsh/blob/b799cb02bf7b01ffec81b2d2df6b42fee56f9b74/website/public/apple-touch-icon.png)
in the same release, copyright 2026 Longbridge, [Apache 2.0](rust/LICENSE-APACHE).
