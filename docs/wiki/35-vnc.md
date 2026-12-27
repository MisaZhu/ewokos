# 35 VNC: Remote Display, Remote Input, and Headless Operation

> Language: **English** | [中文](35-vnc.zh.md)
>
> Goal of this chapter: understand how EwokOS exposes its desktop over the
> network with VNC (RFB 3.8), how to configure it, and how to run a complete
> graphical system on a device that has **no display hardware at all**.
> Read [Chapter 13 Graphics](13-graphics.md) and
> [Chapter 22 The xserverd Compositor](22-xserverd-render.md) first.

## 35.1 Architecture: one node, three roles

The whole feature is two drivers:

- [vncd](../../system/gui/drivers/vncd/vncd.c) mounts `/dev/vnc` and plays
  three roles on that single node:
  1. **Display device** — it implements the standard libdisplay contract
     (pixel shm, ctrl block, `GET_INFO`/`GET_CTRL` fcntl, flush) with the
     geometry of `/dev/disp0`. It is *not* a displayman display; it is a
     mirror target.
  2. **VNC server** — a dedicated pthread runs the RFB 3.8 accept/serve
     loop, diffing the mirrored framebuffer against the previous sent
     frame in 32x32 tiles and shipping Raw / Zlib / ZRLE updates.
  3. **Input device** — remote pointer/key events are decoded into the
     standard EwokOS input formats on the same node: `xmouse` reads
     `mouse_evt_t` (8 bytes), `xim_none` reads the held-key snapshot
     (6 bytes) through keyb.
- [vncdisplayd](../../system/gui/drivers/vncdisplayd/vncdisplayd.c) is an
  optional **headless display driver**: it owns `/dev/disp0` exactly like a
  real `fbdisplayd` but drives no panel. The display shm *is* the virtual
  panel; flush is a no-op.

The frame path (see
[xserver_dev.c](../../system/xwin/drivers/xserverd/xserver_dev.c)):

```
xwin clients ──UPDATE──▶ xserverd ──flush──▶ /dev/disp0 (real panel OR vncdisplayd)
                            │
                            └──mirror──▶ /dev/vnc (vncd) ──RFB 3.8──▶ VNC client
VNC client ──pointer/key──▶ vncd ──read()──▶ xmouse / xim_none ──▶ xserverd
```

xserverd probes `/dev/vnc` periodically; when a live vncd is present it
copies every presented frame into vncd's pixel shm in parallel with the
real panel flush. A slow or dead vncd never stalls the local display or
input delivery. If vncd respawns, xserverd detects the new process UUID
and re-attaches automatically.

## 35.2 Configuration

### Resolution: /etc/display.json

vncd has no resolution settings of its own — it adopts the mode of
`/dev/disp0`, which libdisplayd reads from `/etc/display.json`:

```json
{
    "width": 1280,
    "height": 720,
    "rotate": 0,
    "depth": 32,
    "zoom": 1,
    "logo": "/usr/system/images/logos/ewokos.png"
}
```

`width`/`height` set the VNC desktop size; `rotate` swaps the reported
mode for 90/270 exactly as on a real panel. With `vncdisplayd` the pixel
canvas is always ARGB32 (the `depth` key describes a physical panel format
that does not exist headless, so it is ignored), and the compiled-in
fallback mode is 1024x768 when the file omits `width`/`height`.

### vncd command line

```
vncd [mnt_point] [-p port] [-P passwd | --no-auth] [-f fps] [--no-zlib]
```

| Option | Default | Meaning |
|--------|---------|---------|
| `mnt_point` | `/dev/vnc` | device node to mount |
| `-p port` | `5900` | TCP listen port (VNC display number = port − 5900) |
| `-P passwd` | `ewokos` | VNC DES challenge password |
| `--no-auth` | off | accept clients without authentication |
| `-f fps` | `60` | max update rate, 1–60 |
| `--no-zlib` | off | disable Zlib/ZRLE, Raw only |

### init.rd wiring

Remote input needs two extra readers on `/dev/vnc` (see
[Chapter 11 Boot](11-init.md) for init.rd syntax):

```
@/bin/ipcserv /drivers/virt/vncd /dev/vnc

#remote VNC input: /dev/vnc doubles as a mouse + keyboard device
@/bin/bgrun /sbin/x/xmouse /dev/vnc
@/bin/bgrun /sbin/x/xim_none /dev/vnc
```

## 35.3 Use case A: mirror a real panel

Keep the board's normal `fbdisplayd` (or `dsi_fbdisplayd`) on `/dev/disp0`
and add the three lines above. The local panel and the VNC client show the
same desktop; the remote mouse and keyboard drive the same X session.
This is the default on the QEMU virt image
([porting.qemu](../../porting.qemu/system/etc/xwin/init.rd)).

## 35.4 Use case B: headless device with vncdisplayd

On a device with no panel, replace the display driver line in init.rd:

```
@/bin/ipcserv /drivers/displaymand
@/bin/ipcserv /drivers/virt/vncdisplayd /dev/disp0
...
@/bin/ipcserv /drivers/virt/vncd /dev/vnc
```

Everything else stays identical. `vncdisplayd` rides libdisplayd, so
displayman registration, `/etc/display.json` parsing, the pixel shm + ctrl
block and the splash all behave exactly like a real display driver; only
the scan-out is missing. Its `flush`/`flush_rotate` hooks are no-ops
(pixels are already in the display shm), and `pointer`/`phy_base` stay 0
so every g2d-to-physical and non-cacheable copy path in libdisplayd gates
off — a flush costs zero pixel work. Like other display drivers it accepts
`-c <conf_file>` and `-i <display_index>`.

Build it for any target with the standard driver build, e.g.:

```
make -C system/gui/drivers/vncdisplayd ARCH=aarch64 HW=virt
```

## 35.5 Connecting

Point any VNC client (TigerVNC, RealVNC, macOS Screen Sharing, …) at
`<device-ip>:5900` and enter the password (`ewokos` by default).

For QEMU with user-mode networking, forward the port on the host, e.g.
add `hostfwd=tcp:127.0.0.1:5901-:5900` to the `-netdev user,...` argument,
then connect to `127.0.0.1:5901`.

Notes:

- vncd serves **one client at a time**. When a second client connects,
  the first seat is handed over ("new client connecting, handing over
  seat" in `/dev/log`). A connection that never finishes the handshake
  occupies the seat until its ClientInit timeout expires — if a fresh
  connection gets no banner, retry after a few seconds.
- Diagnostics go to `/dev/log` (`cat /dev/log`): geometry adoption,
  client connect/disconnect, pixel-format negotiation, send failures.

## 35.6 A verified headless example

The headless path was validated on QEMU aarch64 virt with **no ramfb and
no virtio-input devices** — a machine with zero display hardware:

- `/etc/display.json` carried 2560x1440; guest log showed
  `vncd: mirroring /dev/disp0 geometry 2560x1440` and
  `xserverd: mirroring display to /dev/vnc (2560x1440)`.
- A host RFB client received `ServerInit 2560x1440` and a full frame
  showing the complete desktop (status bar, wallpaper, dock).
- An injected RFB pointer event moved the cursor to the requested
  position, confirmed by a second frame capture.

## 35.7 Summary

- `vncd` = display mirror + RFB 3.8 server + remote input on one
  `/dev/vnc` node; xserverd feeds it every presented frame.
- Resolution and friends come from `/etc/display.json` via `/dev/disp0`;
  vncd itself only configures port, auth, fps and encodings.
- `vncdisplayd` turns any device into a headless VNC-only machine by
  replacing `fbdisplayd` — same configuration, same clients, zero
  scan-out hardware.