# System Settings

Build the X desktop and open **System Settings** in Applications, or run
`/apps/settings/settings`. The C++ app uses Widget++, its native Tailwind
utility classes and the system font. The default build installs the native
executable and icon. No JavaScript runtime is required.

Search filters the sidebar. The back and forward
buttons follow page history. Swipe vertically to scroll the sidebar or the
open page independently. Switching pages resets the detail pane to the
top. Only these five pages open.

* **Wi-Fi** displays the current connection and scan results from
  `/dev/wl0`. Select a network to see its signal and security information.
  Remember and Remove manage up to 64 names. These are
  bookmarks local to Settings. The app reads previous NSH bookmarks and
  saves changes in alternating `$HOME/.settings-wifi-0` and
  `$HOME/.settings-wifi-1` snapshots. Without a home directory the list
  lasts for the session. Bookmarks contain no credentials and do not
  change automatic connection policy. Join opens xwifi for network
  selection and password entry. The shared WLAN API lacks a power switch.
* **Bluetooth** uses `/dev/bt0` to power the adapter, start or stop
  discovery, and list devices. Select a device for pairing, unpairing,
  connection and disconnection. The driver handles these asynchronously.
* **Network** shows addresses, subnet masks, gateways, broadcast addresses
  and MAC addresses from `/dev/net0`. Configuration is read-only.
* **Battery** reads charge level and charging status from `/dev/power0`.
  The virtual machine's simulated battery is excluded.
* **General** shows the machine, architecture, CPU core count, memory and
  uptime. Processes opens xprocs.

Refresh automatically polls the current page every three seconds. This
switch is shared across pages until the app closes. Missing hardware or
services show an unavailable state. Use a supported board for radio and
battery verification.

## QEMU verification

Build the virt AArch64 kernel and X desktop. Put QEMU, `mke2fs` and the
AArch64 cross toolchain on PATH. From the repository root run

```sh
python3 porting.qemu/test_settings.py --output /tmp/settings-live
python3 porting.qemu/test_settings.py --fixture --output /tmp/settings-fixture
```

Both runs use a disposable guest without NSH. The first tests the installed
program with virt drivers. The second builds an isolated test executable
with sample radio, network and battery replies. It also checks dragging
a Wi-Fi row in both directions, opening its details and adding and
removing a bookmark. Both runs check page history, search, disabled
placeholders and the automatic refresh switch.

Run `python3 porting.qemu/test_settings_bookmarks.py` with `debugfs` on
PATH to verify NSH migration, save and reload, truncated-slot recovery
and clearing the list under the disposable guest's misa account.
