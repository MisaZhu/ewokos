# Running txiki.js on EwokOS

The optional `txiki` project installs `/bin/tjs`. From the repository root,
initialize the submodules and fetch the pinned upstream sources once.

```sh
git submodule update --init --recursive
make -C projects/txiki fetch
```

## AArch64 virt

Use the EwokOS AArch64 cross toolchain. The smoke test also needs Python 3,
`mke2fs` and `qemu-system-aarch64` on PATH.

```sh
make -C porting.qemu/kernel ARCH=aarch64 PAGE_SIZE=16k QEMU_MEM=1024
make -C porting.qemu/system ARCH=aarch64 x_sys
make -C projects/txiki ARCH=aarch64 HW=virt js-tests-install snake-install
make -C porting.qemu/system ARCH=aarch64 projs txiki
python3 porting.qemu/test_txiki.py --workers --process --loopback
```

The test copies console dependencies from `porting.qemu/system/build_aarch64`
into a temporary ext3 image. Pass `--root DIR` for a different root filesystem
and `--kernel FILE` for a different kernel. The default checks cover the CLI
version, relative and absolute script paths, the module URL, timers and file
I/O in `/tmp`. Use `--workers` for workers and shared memory, `--process` for
child processes and `--loopback` for a TCP round trip through the guest's
`netd`. The optional network device is isolated from the host and the LAN.

## Gaokun3

Use a clean board SDK when switching targets. These commands stage the desktop
files in `hardwares/qcom/8gen3/system/build_aarch64` without writing a device.

```sh
make -C hardwares/qcom/8gen3/system ewokos="$PWD" GAOKUN3=1 x_sys
make -C projects/txiki ARCH=aarch64 HW=8gen3 snake-install
make -C hardwares/qcom/8gen3/system ewokos="$PWD" GAOKUN3=1 projs txiki
```

Run `/bin/tjs --version` in Terminal or `/bin/tjs run /bin/snake.js` in
an XWin session. The demo is optional. Omit `snake-install` to skip it.
See the [project README](../projects/txiki/README.md) for module support,
network dependencies and additional tests.
