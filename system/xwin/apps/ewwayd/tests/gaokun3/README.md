# Gaokun3 temporary native session

This test is specific to the old USB BSP and its root-owned early-PCIe boot.
The EFI application in the perf6 bundle reads separate 8GEN3/KERNEL.BIN and
8GEN3/INITRAMFS.IMG files. The trial changes only the user-space startup path.
Its one-shot behavior cannot restore an ESP or recover a kernel boot failure.
Keep a verified known-good boot medium and prefer a separate test copy.
Verify the P3-capable kernel boots the ordinary SSH/XWin profile before staging.

## Offline build

Set BASE to the board checkout containing the pinned platform_touch maintenance
fixture and dist/gaokun3-touch-production/init.original. Set SDK to the matching
old system/build_aarch64/8gen3 directory. Put the AArch64 bare-metal tools on
PATH. Choose a new private directory for OUT.

```sh
python3 -B prepare.py --baseline "$BASE" --sdk "$SDK" --out "$OUT"
(cd "$OUT" && shasum -a 256 -c SHA256SUMS)
```

The generator checks source fingerprints, compiles and runs the BSP host
fixture, and cross-compiles three programs. The guard and profile are paired
byte-for-byte. It preserves USB and Bluetooth input, touch2, WLAN, SSH,
displaymand, fbdisplayd and fontd. It omits the already-running pcied and X
services. Build ewwayd separately with WAYLAND_GK_NATIVE=yes and the new P3
transport libraries.

## Staging checks

Use only a separately authorized target. Verify /etc/init.rd and
/drivers/matebook/touch2 against the original production copies. The expected
SHA-256 values are a95ae77ee32f55f84fff37a8f6637d5f60273a20d873bbacc1956a204c9327c2
and 734c0028bafd6df8da9bbf1f9e65a04485a739baf3ef48214458e2e3851f79bb.
Check /bin/shell against the trusted BSP copy with owner 501, group 0, mode
0755 and size 204608. Require absent /etc/cap.json, /etc/init0.rd and all
destination files. The init-generated /etc/.init0.rd.no-pcied, if present,
must be a root-owned regular file without group or world write access.
Stop on a mismatch. Never replace the usual /etc/init.rd or the cap policy.

Stage the five manifest files plus ewwayd in a private /home/misa/wlnative
directory. Verify hashes after transfer. Run each command individually and
check its result. Do not proceed to the entry step on a failed check.

```sh
/bin/chmod 755 /home/misa/wlnative/ewwayd
/bin/chmod 755 /home/misa/wlnative/wl_status
sudo /bin/cp -n /home/misa/wlnative/wl_once /sbin/wl_once
sudo /bin/chmod 755 /sbin/wl_once
sudo /bin/cp -n /home/misa/wlnative/wl_once.rd /etc/wl_once.rd
sudo /bin/chmod 644 /etc/wl_once.rd
sudo /bin/cp -n /home/misa/wlnative/wlsession /bin/wlsession
sudo /bin/chmod 755 /bin/wlsession
```

Read back each installed file and compare with SHA256SUMS on the host. Confirm
root ownership, mode and size. Only then install the one-line entry, using a
0644 source. Verify root ownership, mode and hash again before booting.

```sh
/bin/chmod 644 /home/misa/wlnative/init0.rd
sudo /bin/cp -n /home/misa/wlnative/init0.rd /etc/init0.rd
```

## Verification and rollback

The foreground guard requires the filtered boot parent, disables and flushes
the entry, removes it, validates the profile, then runs the trial. It remains
alive to prevent a second driver stack on this boot. The launcher drops to
misa before executing anything under /home. SSH starts before the compositor.
Check the following as misa and repeat after opening Notes and Calculator.

```sh
/home/misa/wlnative/wl_status
/home/misa/wlnative/ewwayd capture
```

Expect ok=1, consumed=1, one guard, a running SSH daemon, zero X processes,
one native compositor and wrong_user=0. Check notes and calc counts and
compare display dimensions, nonblack pixel count and framebuffer hash across
changes. These are indirect checks and cannot establish physical scanout or
touch accuracy. Avoid collecting actual screen contents or full process lists.

After confirming /etc/init0.rd is absent, a subsequent boot runs the ordinary
profile. If the guard failed before consumption, inspect the entry and verify
its identity before removing only the trial entry on an authorized target.
A failure before user-space startup leaves it armed. The filtered copy alone
is inert. The auxiliary binaries and profile remain installed until separately
removed. No bootloader or kernel rollback is performed.

## Desktop 2.0 full-image profile

This profile uses the newer root-owned shell and board startup file. It is
separate from the older touch2 profile above. Use an offline copy of
`etc/init.rd` and `bin/shell` in ROOT, the pinned platform_touch fixture
in BASE, and the matching Desktop 2.0 8gen3 user SDK.

```sh
python3 -B prepare.py --baseline "$BASE" --sdk "$SDK" --desktop-v2-root "$ROOT" \
  --p10 persistent --out "$OUT"
(cd "$OUT" && shasum -a 256 -c SHA256SUMS)
```

The builder pins both file digests and rejects an older fixed-size process
table SDK using the compiled UUID accessor. The generated `stage` tree contains only
the five additions needed on the offline image. Install as root:root, directories
and executables 0755 and /etc files 0644. Require the original root-owned 0755
shell (207256 bytes), an early pcied owner, no cap.json, and no other numbered
init profiles. Do not replace the normal init.rd. Its services run in original
order, skipping the prestarted pcied and inserting a foreground session after
font loading. This keeps the RAM filesystem, SSH, platform_touch, WLAN,
Bluetooth and display configuration unchanged.

The supervisor switches to misa before setting NSH_LANG=zh and running
`/apps/ewwayd/ewwayd gk-native`. Use the system-path build of the compositor.
Normal exit, missing compositor or handshake timeout allows the script to
continue into Misa once the child has exited. To restore regular boot offline,
remove the generated /etc/init0.rd and /etc/wl_keep together. A failed kernel,
driver stall, or unkillable compositor needs separate recovery.
