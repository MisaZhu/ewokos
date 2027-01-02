<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/ewokos_1280_transparent.png">
    <img alt="EwokOS logo" src="docs/images/ewokos_1280_white.png" width="200">
  </picture>
</p>

# EwokOS

> Language: **English** | [中文](README.zh.md)

[![EwokOS Cover](https://img.shields.io/badge/EwokOS_cover-live-0e7c6b)](https://misazhu.github.io/ewokos/webpages/)
[![GitHub commit activity](https://img.shields.io/github/commit-activity/m/MisaZhu/ewokos)](https://github.com/MisaZhu/ewokos/commits/main/)
[![GitHub License](https://img.shields.io/github/license/MisaZhu/ewokos)](https://github.com/MisaZhu/ewokos/blob/main/LICENSE)

EwokOS is a lightweight microkernel operating system **built for edge computing in the AI era**, adapted to a wide range of platforms: QEMU, Raspberry Pi families, x86, RISC-V, Qualcomm 8gen3, NVIDIA Jetson Orin Nano, handhelds, and more. EwokOS is **not a fork or modification of Linux or any other existing OS** — the kernel, user-space services, GUI/window system, and native C library (`libewoksys`) are all written from scratch for this project; only portable third-party libraries (zlib, wolfssl, FreeType, etc.) and the cross-toolchain runtime are bundled on top. The project combines a small kernel with a large user-space stack — core services, storage, graphics, an X-like desktop, networking, and board-specific drivers — so the system stays elastically composable, and drivers or application modules can be replaced and upgraded at runtime. Standard graphics and compute APIs (GLES2/EGL, Vulkan, OpenCL, and the CUDA-compatible KUDA) let applications use software or board-specific back ends, including on-device quantized LLM inference on supported boards (see [Why EwokOS Fits the AI Era](#why-ewokos-fits-the-ai-era)). EwokOS also remains a practical platform for OS learning, system bring-up, and hands-on experimentation.

**→ [EwokOS live cover](https://misazhu.github.io/ewokos/webpages/)** — a data-driven cover with two entries: screenshots of the running system, and the kuda/kudacc platform map (five BSPs, four compiler backends, the build/load path and the toolset on top) ([source](docs/webpages/index.html)).

## Author

Misa.Z 

## What This Repository Contains

This repository is the main EwokOS source tree. It contains:

- The microkernel core and architecture layers
- Base userland, libc pieces, shell, and system daemons
- GUI, display, audio, and image libraries
- An X-like window system and desktop applications
- Networking tools and services such as SSH, SCP, Telnet, HTTP, and ping
- Machine-specific ports for QEMU, Raspberry Pi, x86, RISC-V, handhelds, and board variants
- Extra software through the `projects/` submodule (browser, emulators, games, GPU API stacks), plus machine-local apps under `hardwares/*/`
- A native GNU development toolchain through the `devtools/` submodule (GNU make, binutils, GCC/G++ running inside EwokOS itself)

The build is intentionally machine-centric. Instead of one monolithic top-level build, each target under `porting.qemu/` or `hardwares/*/` provides its own kernel and rootfs recipes.

## Latest Progress

Recent work visible in the current branch includes:

- **Trace (tracefs)**: `tracefsd` mounts a Linux-style tracefs view at `/sys/kernel/tracing` (`trace_marker`, `trace`, `trace_pipe`, `tracing_on`, `events/sched/*/enable`, `set_event`, `current_tracer`); the kernel ftrace-text ring records `sched_switch`/`sched_waking`/`sched_wakeup` and user `trace_begin`/`trace_end`/`TRACE_SCOPE`/raw markers; `/bin/trace info|start|stop|clear|record|dump` wraps the files and exports Perfetto-readable files (default `/tmp/trace.txt`) (see [wiki 36](docs/wiki/36-trace.md), [中文](docs/wiki/36-trace.zh.md))
- **IPC fastpaths** (aarch64): `IPC_FAST` register rendezvous (arguments ride in syscall registers, same-core direct handoff to the server worker, reply written back to caller registers — zero payload copy) and `IPC_FAST_BUF` folded wait (synchronous replies single-copied into the caller's captured buffer, GET_RETURN folded into CALL) now accelerate every synchronous IPC transparently, with `IPC_NO_FAST_BUF` as the opt-out baseline; vfsd's wait-queue calls, sessiond reload and the HID drivers migrated to the register path, and `CAP_SHM` adds capability-authorized shared-memory attach (`shm_cap_mint`/`shm_cap_map`, owner-minted and uuid-pinned) — exercised by the new `ipcbench`/`ipcecho` pilot pair (see [wiki 09](docs/wiki/09-ipc.md), [中文](docs/wiki/09-ipc.zh.md))

- **Native GNU toolchain** (`devtools/` submodule): GNU make 4.4.1, binutils 2.43.1 and GCC/G++ 14.2.0 now run *inside* EwokOS (aarch64) — `gcc -o test test.c` and `make` work in the guest against the SDK and EWOK_STL, no host cross-compiler needed. Build it with `make dev` from any machine's `system/` directory (see [devtools/README.md](devtools/README.md), [中文](devtools/README.zh.md))

- **lighttpd web console** (`projects/lighttpd`): a static port of upstream lighttpd 1.4.85 with native wolfSSL TLS (`mod_wolfssl`, no OpenSSL anywhere); the bundled `www` docroot serves live `sysinfo`/`top`/`svcinfo` dashboards (fed by the new `-j` JSON output modes) plus a browser-based terminal, wired into the `virt` boot
- `xeyes`: the classic X11 eyes demo rebuilt as a frameless, transparent `XWIN_STYLE_SPRITE` window whose pupils follow the screen-wide pointer through the new `X_DCNTL_GET_POINTER` xserverd control
- Platform tree tidy-up: `hardwares/virt.riscv` is now `hardwares/qemu.riscv`, and `x2lite.rk3128` moved to `hardwares/powkiddy/rk3128` (build identifiers such as `HW=virt` are unchanged)
- Dynamic DMA / contiguous shared-memory allocation: `sys_dma` and `shm_contig` are now **range constraints over general allocable RAM** instead of static carve-outs — contiguous runs are claimed on demand (`mm_alloc_contig` with page-migration compaction), idle pages stay reusable by every process, and the old multi-block DMA registration API and cacheable-flag variants were removed; `sysinfo` reports live occupancy instead of configured pool sizes
- Vulkan on Qualcomm 8gen3 (Adreno 690): the `projects/vulkan` stack runs real GPU graphics/compute dispatches on the board, and `vkolddisp` is now a retro CRT terminal wired to `/bin/shell`; a fullscreen GPU wedge was root-caused to the cooperative rasterizer's one-workgroup-per-textured-triangle dispatch shape and fixed by tessellating fullscreen coverage into a grid mesh (pixel-exact, GPU path kept)
- Four real GPU back ends now share one **OpenGL ES 2.0 / EGL** front end: Raspberry Pi 5 (VideoCore VII / V3D 7.1), Raspberry Pi 4/CM4 (VideoCore VI / V3D 4.2, the `raspix` image), Qualcomm 8gen3 (Adreno 690, mesa freedreno/ir3) and NVIDIA Jetson Orin Nano (GA10B Ampere, a hand-written NIR → sm_87 SASS compiler) — the same GLES apps run on CPU or any of the GPUs without source changes
- **KUDA** (`projects/kuda`): a CUDA-driver-API-compatible compute layer (`kuInit`/`kuModuleLoad`/`kuLaunchKernel`, streams, events, occupancy) with a machine-independent core, a CPU simulation fallback and per-machine BSP back ends; CUDA-compatible **graphs** (`cuGraph*` surface + stream capture) replay whole launch batches with one doorbell on GA10B and in-order replay through each BSP's own dispatch on Adreno 690, SpacemiT K3, A210 TORQ and raspi5 VideoCore VII (see [wiki 32](docs/wiki/32-kuda-graph.md), [中文](docs/wiki/32-kuda-graph.zh.md)); on Adreno 690 its batched/chained compute launches drive quantized LLM inference at ~50 tok/s (Llama-3.2-1B Q4_K_M) and ~15.6 tok/s (Qwen3-4B Q4_K_M), board-measured
- **kudacc** (`projects/kudacc`): a fully in-house, nvcc-shaped CUDA device compiler — one `.cu` source becomes an sm_87 cubin (GA10B), an Adreno 690 `ops.q8b` image, a V3D 7.1 `ops.v3d` image (raspi5 VideoCore VII QPUs) **and** an RV64+RVV `.rvk` PIC image (SpacemiT K3 A100 cores, RV64GCV + IME2), packed into one `kfatbin` container, with no NVIDIA toolchain or VM in the loop; on Orin Nano, [Llama, Qwen and Gemma](docs/benchmark/orin-nano-step-by-step.md#orin-kudacc-nvcc) each generated 1000 tokens with text matching the nvcc reference byte for byte. In [same-executable comparisons](docs/benchmark/orin-nano-step-by-step.md#orin-kudacc-three-final), kudacc decode throughput differed from nvcc by **−1.66% (tanh320), +1.34% and +4.53% (both §8.130 build P)**, respectively. The newer final3 runs reached 91.75, 27.56 and 18.60 tok/s without a matching nvcc run on that executable. On raspi5 the 39-kernel `ops.v3d` is board-verified (`llm --selftest` 0 FAIL / 504 PASS, quantized decode ~15.5 tok/s after the q6k 212-byte pad repack), and the RV path is QEMU-verified (built-in ops + 57 custom CUDA kernels) plus board-verified on K3 with GGUF LLM inference on the compiled modules (see [wiki 31](docs/wiki/31-kudacc.md), [中文](docs/wiki/31-kudacc.zh.md))
- **PyTorch on KUDA** (`projects/PyTorch`): an inference-first, PyTorch-compatible `torch` subset — `libtorch.a` C core + static `_torch` CPython builtin + pure-Python `torch`/`torch.nn` package — whose operators dispatch through KUDA on the CPython 3.12 port; the compute layer's first framework-level consumer, verified by an 83-assertion C selftest, a 23-case guest suite and an MLP demo passing on cpu and kuda (see [wiki 29](docs/wiki/29-pytorch.md), [中文](docs/wiki/29-pytorch.zh.md))
- **vLLM on KUDA** (`projects/vLLM`): a vLLM-compatible serving subset — an offline `LLM`/`SamplingParams` engine with continuous batching and paged KV blocks (copy-on-write fork, prefix caching), GGUF / HuggingFace safetensors / npz loading with Q4_K/Q6_K weights kept quantized through the KUDA `q4k_gemv`/`q6k_gemv` kernels, and an OpenAI-compatible HTTP server (`/v1/models`, `/v1/completions`, `/v1/chat/completions` with SSE streaming) — pure Python over the torch subset, verified by 67 host/guest engine tests, a 13-check OpenAI protocol suite and host→guest serving on QEMU virt (see [wiki 30](docs/wiki/30-vllm.md), [中文](docs/wiki/30-vllm.zh.md))
- **TORQ-Tile on XuanTie A210.** KUDA's TORQ back end provides an RVV 1.0 path for quantized Llama inference on the XuanTie CPU. It uses [TORQ-Tile](https://github.com/XUANTIE-RV/torq-tile) microkernels for Q4_K/Q6_K and FP32 operations and runs the remaining model operators on RVV. Initialize `projects` and `hardwares` with `git submodule update --init projects hardwares`. Build with `make -C hardwares/zhihe/a210/system rootfs TORQ_AUTO_FETCH=1` to fetch TORQ-Tile on demand, or set `TORQ_TILE_DIR` to a local checkout. See the [A210 integration guide (Chinese)](docs/a210/README.md).
- **OpenCL 1.2** (`projects/opencl`) and **Vulkan 1.0** (`projects/vulkan`) stacks: standard Khronos-style APIs with an always-present CPU device plus a GPU device on machines with a CL compute path (V3D CSD / Adreno); SPIR-V is interpreted on CPU or transpiled to on-device GLSL compute, with pixel-exact CPU fallback outside the GPU subset
- New machine ports: `hardwares/qcom/8gen3/` (Radxa Dragon SC8280XP, UEFI + PXE boot, NVMe rootfs, Adreno 690 GPU + Hexagon NPU) and `hardwares/nvidia/orin.nano/` (Jetson Orin Nano Tegra234, UEFI boot, GA10B GPU with the full secure-boot chain and board-verified compute/3D)
- Runtime dynamic loading (`dlopen`/`dlsym`/`dlclose`) on AArch64: a user-space ELF dynamic loader (`libdl`) over a new kernel anonymous-mapping window with real per-page **W^X** permissions, a cache-sync syscall, and a build-time generated host ABI export table — boot-verified by a self-test on `porting.qemu` (see [Dynamic Library Support](#dynamic-library-support-dlopen))
- Ext3 ported as the default root filesystem with ext4 support (extent tree, 64-bit group descriptors/flex_bg, metadata_csum): `sdfsd` serves journaled, crash-safe ext3/ext4, with automatic ext2-compatible fallback when no journal is present; the kernel boot loader reads ext2/ext3/ext4 directly
- SD card write performance improvements, including Raspberry Pi SD driver speed-ups, removal of per-write verification, and write-cache flushing tuned for ext3; the Raspberry Pi 5 SD bus additionally switches to 50 MHz high-speed mode after startup
- Display rotation speed-ups via arch-accelerated `graph_rotate_to_arch` paths (ARM, AArch64, x86) and a faster display daemon
- Larger projects (browser, `macemu`, `minivmac`, `nesemu`, `opengl`, `video`, `saver`) moved into the new `projects/` tree
- The `opengl` stack now exposes a standard **OpenGL ES 2.0 / EGL** API (`libGLESv2`/`libEGL`) over `portablegl`, with real GPU acceleration on Raspberry Pi 5, Qualcomm 8gen3 and Jetson Orin Nano that stays engaged across window resizes
- `macemu` HiDPI mode support
- Simplified, rewritten Makefiles across the `system/` build trees

These items come directly from the latest commits in the current checkout and reflect active development rather than historical roadmap text.

## Architecture Overview

EwokOS follows a microkernel-oriented design:

- The kernel handles low-level memory management, scheduling, interrupts, IPC, semaphores, signals, and process state
- User-space services implement most system behavior, including boot orchestration, service discovery, filesystems, display management, and networking
- Graphics is built on framebuffer/display services plus an X-like window system
- Networking is implemented through user-space drivers and daemons
- Machine ports provide the BSP, boot glue, storage drivers, interrupt/timer setup, and deployment flow for each target

### Core Runtime Flow

At a high level:

1. The kernel boots and initializes MMU, IRQ, DMA/shared memory, scheduler state, and platform services.
2. The kernel launches `/sbin/init`.
3. `init` starts core user-space services such as `core`, `vfsd`, and storage helpers.
4. Machine-specific init scripts bring up console, GUI, network, and X sessions.
5. When X is enabled, the default desktop session launches window manager and desktop tools.

## Why EwokOS Fits the AI Era

AI-driven development and AI workloads both favor systems that are small, recomposable, and forgiving of rapid change. EwokOS's microkernel design happens to provide exactly that:

- **Elastic system configuration.** The kernel stays minimal; almost everything else — filesystems, display, networking, drivers — is a user-space service assembled per target. Each machine port composes its own rootfs from independent recipes (`make basic` / `network` / `gui` / `x`), so a system can scale from a headless sensor node to a full GPU desktop by adding or removing modules, not by re-architecting the kernel. An AI agent (or a product line) can generate a new device configuration by recombining existing services.
- **Drivers and services that can be replaced at runtime.** Drivers are ordinary processes registered with the `core` service registry, not kernel code. The registry explicitly allows a replacement process to re-register the same service id once the previous owner is gone, so a driver or daemon can be upgraded by dropping in a new binary and restarting it — no kernel rebuild, no reboot, and clients re-discover the service through the same id. A buggy AI-generated driver crashes in user space and can be swapped out, instead of panicking the whole system.
- **Application modules that upgrade themselves.** With the `dlopen` plugin facility (AArch64, kernel-enforced W^X), an application can load new `ET_DYN` modules from `/lib` at runtime against a stable host ABI. Shipping a new capability — a codec, an operator kernel, a UI plugin — means copying a `.so` into the rootfs, not relinking or reflashing the app. Combined with per-service upgrades above, the system supports continuous, piecemeal evolution rather than monolithic image updates.
- **AI workloads already run on-device.** The KUDA compute layer drives quantized LLM inference on Adreno 690 (~50 tok/s on Llama-3.2-1B Q4_K_M), and the Hexagon NPU has a native test stack. Common compute APIs let applications reuse host-side code across board-specific execution paths. A PyTorch-compatible inference subset (`projects/PyTorch`) now brings the same operator family to ordinary `torch` Python code through the CPython 3.12 port, and a vLLM-compatible serving subset (`projects/vLLM`) turns it into a batching inference engine with an OpenAI-compatible HTTP endpoint.
- **A codebase an AI agent can actually own.** The kernel is small enough to read end to end, there is no hosted-libc or distro dependency chain, and the QEMU flow gives a complete build → boot → test loop (`make && make run`) on a laptop. That makes EwokOS a practical substrate for AI-assisted OS development: an agent can understand the whole system, modify a driver or service, and verify the change in an emulator within minutes.

## Highlights

- Microkernel core with scheduling, VM/MMU support, IPC, signals, semaphores, and SMP-aware code paths
- User-space services including `init`, `core`, `vfsd`, `sdfsd`, `displaymand`, `xserverd`, `netd`, `sshd`, `telnetd`, and `httpd`
- Native GUI and desktop stack with framebuffer rendering, themed window managers, and graphical apps
- Networking tools including `ssh`, `scp`, `ping`, `host`, HTTPS test tooling, and WebSocket test tooling
- Multiple machine ports for QEMU, Raspberry Pi families, x86, RISC-V, handheld devices, and special-purpose boards
- Ext3 root filesystem image generation in-tree as the default (journaled, with ext2-compatible fallback); FAT32 support is also part of the broader stack
- Real GPU acceleration on four GPU targets — Broadcom VideoCore VI (Pi 4/CM4) and VII (Pi 5), Qualcomm Adreno 690 and NVIDIA GA10B (Ampere) — behind standard GLES2/EGL, Vulkan, OpenCL and CUDA-compatible (KUDA) APIs
- Runtime dynamic loading (`dlopen`) of `ET_DYN` plugin `.so` objects on AArch64, with kernel-enforced W^X and a POSIX `<dlfcn.h>` API
- PyTorch-compatible inference subset (`torch` + `torch.nn`, npz save/load) over KUDA on the CPython 3.12 port — `import torch` works on the microkernel
- vLLM-compatible serving subset (`projects/vLLM`) over the torch subset — `from vllm import LLM` and an OpenAI-compatible HTTP server (SSE streaming) work on the microkernel

## Directory Structure

```text
ewokos/
├── README.md
├── LICENSE
├── kernel/
│   ├── dev/                  # Common kernel device headers
│   ├── kernel/               # Kernel core: proc, IPC, VM, scheduler, syscalls
│   ├── lib/                  # Kernel-side helper libraries and ext2/ext3 readers
│   ├── loadinit/             # Early userspace loading helpers
│   └── platform/             # ARM, AArch64, RISC-V, x86 architecture code
├── system/
│   ├── basic/                # Base userland, shell, core services, libc pieces
│   ├── gui/                  # Display, graphics, fonts, audio/image helpers
│   ├── network/              # Network tools, daemons, and related libraries
│   ├── platform/             # Userland platform build rules
│   └── xwin/                 # X-like window system, libs, apps, and WMs
├── porting.qemu/
│   ├── kernel/               # Recommended QEMU virt kernel target
│   └── system/               # Recommended QEMU virt rootfs target
├── hardwares/
│   ├── clockwork/            # Clockwork Pi PicoCalc target
│   ├── lego.ev3/             # LEGO Mindstorms EV3 port
│   ├── miyoo/                # Miyoo handheld port
│   ├── nvidia/               # NVIDIA Jetson Orin Nano port (GA10B GPU)
│   ├── orangepi/             # Orange Pi port
│   ├── powkiddy/             # PowKiddy RK3128 target
│   ├── qcom/                 # Qualcomm 8gen3 port (Adreno 690 GPU + Hexagon NPU)
│   ├── raspi5/               # Raspberry Pi 5 port and add-ons
│   ├── raspix/               # Raspberry Pi family ports and many overlays
│   ├── qemu.riscv/           # QEMU RISC-V virt target
│   ├── x86/                  # x86 PC-style target
│   └── zhihe/a210/           # Zhihe A210 RV64 board support
├── projects/                 # Larger standalone projects: browser, camera, cube,
                              # ereader, games, git, imgui, kllm, kuda, llm, macemu,
                              # minivmac, nesemu, nx11, opencl, opengl, PyTorch,
                              # re3, saver, sdl2, video, vLLM, vulkan
└── devtools/                 # Native GNU toolchain port: make, binutils, gcc/g++
                              # running inside EwokOS (build with `make dev`)
```

### Key Source Directories

- `kernel/kernel/src/`: scheduler, process model, IPC, MMU, IRQ, semaphore, signal, syscall dispatch
- `kernel/platform/`: architecture-specific boot, interrupt, and MMU code
- `system/basic/sys/`: `init`, `core`, `vfsd`, and rootfs/filesystem daemons
- `system/basic/bin/`: shell and command-line tools
- `system/gui/`: display stack, graphics libraries, font and image support
- `system/xwin/`: X client libraries, input helpers, window managers, and desktop apps
- `system/network/`: network commands, libraries, and daemons
- `hardwares/*/kernel/`: board support packages and per-target boot logic
- `hardwares/*/system/`: per-target rootfs packaging, drivers, config, and init scripts
- `hardwares/*/3rd/`: board overlays and third-party device integrations

## Supported Architectures

| Architecture | Tool Prefix | Notes |
|-------------|-------------|-------|
| ARM32 | `arm-none-eabi-` | Used by several classic ARM and embedded targets |
| AArch64 | `aarch64-none-elf-` | Used by `porting.qemu`, Raspberry Pi 5, and modern ARM64 ports |
| RISC-V 64 | `riscv64-unknown-elf-` | Used by `hardwares/qemu.riscv/` and `hardwares/zhihe/a210/` |
| x86 / x86_64 | target-specific toolchain flow | Implemented in the dedicated `hardwares/x86/` port |

## Target Support Matrix

Support below is based on the checked-in source tree and build recipes in this checkout. Hardware validation depth can vary by board.

| Target Path | Architecture | Typical Use | Current Support Level | Notes |
|------------|--------------|-------------|-----------------------|-------|
| `porting.qemu/` | ARM32 / AArch64 | QEMU bring-up and development | Recommended, most complete | SMP, ext3 rootfs, VirtIO block/net/input/sound, 9P host share |
| `hardwares/raspix/` | ARM family | Raspberry Pi family | Strong, board-focused | Broad add-on ecosystem under `3rd/`, Wi-Fi, camera, audio, LCD/touch overlays |
| `hardwares/raspi5/` | AArch64 | Raspberry Pi 5 | Active and advancing | WLAN, USB host, Bluetooth HID (keyboard/mouse/gamepad), fan control, NVMe FS daemon, LCD HAT integrations; VideoCore VII GPU 2D/3D + KUDA with kudacc-compiled V3D compute (`ops.v3d`, board-verified); see the [benchmark guide](docs/benchmark/raspi5-kuda-step-by-step.md) |
| `hardwares/qcom/8gen3/` | AArch64 | Radxa Dragon QCOM8GEN3 (SC8280XP / 8cx Gen3) | Active hardware port | Adreno 690 GPU (GLES/Vulkan/OpenCL/KUDA), Hexagon NPU, UEFI + PXE boot, NVMe ext3 rootfs, WLAN/BT/USB |
| `hardwares/nvidia/orin.nano/` | AArch64 | NVIDIA Jetson Orin Nano (Tegra234) | Bring-up port | GA10B GPU (secure boot + compute + 3D board-verified), UEFI loader, ramfs rescue shell, Ethernet, BPMP/PCIe/I2C/GPIO/SDHCI/xHCI foundation |
| `hardwares/apple/m4/` | AArch64 | Apple Mac mini M4 (AGX G16G, Apple9) | Active hardware port | UEFI → ANS2 NVMe ext3 rootfs, 10-core SMP, HDMI + Type-C DP 5120×2160@60 HiDPI desktop, AGX 2D/3D + KUDA/kudacc `ops.m4` (board-verified LLM decode 204–206 tok/s), BCM4388 Wi-Fi/BT, DWC3 USB host, audio, H.264/HEVC/VP9 decode |
| `hardwares/x86/` | x86 / x86_64 | PC-style QEMU target | Strong | Full machine-local kernel and system recipes with GUI/X stack |
| `hardwares/qemu.riscv/` | RISC-V 64 | QEMU RISC-V virt | Good kernel and desktop bring-up | Base, GUI, and X flow present; network integration is lighter than `porting.qemu` |
| `hardwares/spacemit/k3/` | RISC-V 64 | SpacemiT K3 (8× X100 + 8× A100) | Brought up on hardware | 16-core HMP; KUDA + kudacc-compiled CUDA (RV64GCV/IME2 `.rvk`) on the A100 cores, `k3_rvk_check` operator suite, GGUF LLM inference; see the [Quickstart](hardwares/spacemit/k3/docs/QUICKSTART.md) |
| `hardwares/zhihe/a210/` | RISC-V 64 | Zhihe A210, CPU RVV inference | Serial and compute bring-up | UART4 and TORQ-Tile. Board testing passed the self-checks and generated 96 tokens with Llama 3.2 1B. |
| `hardwares/miyoo/` | ARM32 | Handheld target | Active port | Custom drivers for audio, graphics, storage, and handheld-specific setup |
| `hardwares/orangepi/` | ARM / AArch64 family | Orange Pi board work | In-tree port | Kernel, system, and board packaging files are present |
| `hardwares/lego.ev3/` | ARM32 | LEGO Mindstorms EV3 | In-tree port | Includes EV3-specific drivers and packaging flow |
| `hardwares/powkiddy/rk3128/` | ARM32 | RK3128 target | In-tree port | Kernel and system recipes are present |
| `hardwares/clockwork/picocalc/` | ARM target | Clockwork Pi PicoCalc | Specialized target | Separate board package with custom kernel/system setup |
| `hardwares/raspix/3rd/clockwork/uconsole/` | console/display environment | Clockwork uConsole support files | Specialized support tree | `raspix` overlay focused on device/display and board support assets |

## Board and Peripheral Support

The tree already includes a large amount of board-specific and peripheral work.

### Storage and Filesystems

- Ext3 root filesystem image generation is the default build flow, with journaling for crash safety; cards without a journal are served in ext2-compatible mode
- The kernel boot loader can read ext2/ext3/ext4 directly to load init
- FAT32 support has also been ported into the stack
- SD and MMC support exist across many machine BSPs, with recent write-path speed-ups (faster Raspberry Pi SD transfers, removed per-write verification)
- Raspberry Pi 5 includes `nvmefsd` in its system drivers

### Display and Input

- Framebuffer-based display stack
- X-like desktop window system
- Multi-display work is actively landing
- USB keyboard and mouse support on QEMU and x86-style targets
- Bluetooth keyboard, mouse, and gamepad support on Raspberry Pi targets through the unified `btd` daemon: both classic BR/EDR HID and BLE HOGP links, with pairing/bonding persistence (`/etc/bt/bt.json`), several simultaneous classic and LE sessions, and per-link release synthesis so a dropped device never leaves a stuck key. Reports are re-published by `hid_keybd`, `hid_moused`, and `hid_joystickd` and feed the standard X input stack (`xim_none`/`xmouse`), so Bluetooth devices drop into the same chain as USB ones
- Touch controller integrations under Raspberry Pi add-on trees such as `gt911` and `xpt2046`
- Many LCD HAT and Waveshare-style overlay trees for Raspberry Pi boards

### Networking

- User-space networking stack and daemons
- `ssh`, `scp`, `ping`, `host`, `telnet`, `https_test`, and `ws_test`
- `sshd`, `telnetd`, `httpd`, `lighttpd` (wolfSSL TLS web server with a live web console, `projects/lighttpd`), and machine-specific network drivers
- Raspberry Pi WLAN work with Broadcom-related sources under `hardwares/raspix/` and `hardwares/raspi5/`

### Graphics and Desktop

- Framebuffer rendering, 2D helpers, fonts, PNG/JPEG/GIF/SVG/TGA support
- Arch-accelerated graphics paths, including scaling and rotation (`graph_rotate_to_arch`) for ARM, AArch64, and x86
- X client libraries in both C and C++ forms
- Desktop apps under `system/xwin/apps/`: `xterm`, `xfinder` (file manager), `xapps` (app grid), and `setup` — a macOS-style unified settings app (Wi-Fi / Bluetooth / Appearance / Window Manager / Terminal panes) with per-user persistence under `~/.setup/`; the old `xwifi`, `xbt`, `xtheme`, and `xwm_theme` apps were folded into it
- Utility and demo apps grouped under `system/xwin/apps/utils/` (`xread`, `ximg`, `xlog`, `xeyes`, `xcores`, `xprocs`, ...); `calculator`, `clock`, `calendar`, and `SndPlayer` live in `projects/apps`, and the `cards`/`mine` games in `projects/games`
- Alternate window managers under `system/xwin/xwm/` (`opencde` — the default, replicating SGI IRIX 4Dwm Motif decoration — plus `ewokwm`, `misawm`, `openlook`)
- A software **OpenGL ES 2.0 / EGL** stack (`opengl`) with on-device GLSL compilers and real GPU offload on Raspberry Pi 5 (VideoCore VII), Raspberry Pi 4/CM4 (VideoCore VI, `raspix`), Qualcomm 8gen3 (Adreno 690) and Jetson Orin Nano (GA10B) — see [3D Graphics and OpenGL](#3d-graphics-and-opengl)
- **Vulkan 1.0** (`vulkan`) and **OpenCL 1.2** (`opencl`) stacks with CPU + GPU devices, and **KUDA** (`kuda`), a CUDA-driver-API-compatible compute layer — see [GPU Compute: Vulkan, OpenCL and KUDA](#gpu-compute-vulkan-opencl-and-kuda)

### 3D Graphics and OpenGL

The `projects/opengl` tree provides a real **OpenGL ES 2.0 / EGL** stack that runs on EwokOS without a hosted GPU driver. Apps write standard GLES2/EGL code — `<GLES2/gl2.h>` + `<EGL/egl.h>`, `glCreateShader`/`glDrawArrays`/`eglSwapBuffers` — and never touch the back end directly:

- **`gles`** (`libs/gles`) — the standard API front end, built as **`libGLESv2.a` + `libEGL.a`** and shipping the usual `GLES2`/`GLES3`/`EGL`/`KHR` headers. It layers a CPU GLSL ES interpreter (`src/glsl`) and a single engine adapter (`src/engine/pgl_engine.c`) over `portablegl`. An app links only `-lEGL -lGLESv2` (plus `glcommon` and the system X/graph libs); `portablegl` and the machine's GPU compiler back end are merged into `libGLESv2.a` as private intermediates and stay invisible.
- **`portablegl`** (`libs/gles/portablegl`) — a small, self-contained OpenGL ES 2.x-style rasterizer (vertex/fragment shaders, VBOs, textures, depth test) that renders into an EwokOS framebuffer. It is the engine behind the GLES API.
- **`glcommon`** (`libs/glcommon`) — math and GL helper utilities shared by the apps.
- **`pglcompiler`** (`libs/gles/pglcompiler`) — the vendored **mesa GLSL → NIR front end** shared by every GPU-capable machine (upstream pin in `VENDORED.txt`). Each machine pairs it with its own back end, selected by `PGL_G3D_COMPILER_DIR` in the machine's `system/make.inc`:
  - **`v3dcompiler`** (`hardwares/raspi5/system/libs/v3dcompiler`) — the mesa Broadcom V3D back end: GLSL ES 3.10 → NIR → VIR → **V3D 7.1 QPU** code, compiled on the device.
  - **`v3dcompiler`** (`hardwares/raspix/system/libs/v3dcompiler`) — the same mesa Broadcom back end built for **V3D 4.2** (Pi 4/CM4, VideoCore VI). The shared `raspix` image queries the live V3D version at init and declines to the CPU/NEON rasterizer on unsupported silicon (Pi 3's V3D 2.1 has no CSD compute; Pi 5 boards use the `raspi5` image).
  - **`adrenocompiler`** (`hardwares/qcom/8gen3/system/libs/adrenocompiler`) — the mesa freedreno/**ir3** back end targeting **Adreno 690** (a6xx, SC8280XP), with the compute NIR lowerings the gallium driver normally performs.
  - **`nvcompiler`** (`hardwares/nvidia/orin.nano/system/libs/nvcompiler`) — a hand-written pure-C **NIR → sm_87 SASS** back end for **GA10B** (Ampere): SASS encoder + register allocator + structured control flow, synthesized into a cubin and launched through the GPU's QMD path. Validated bit-exactly against nvcc 13.5 sm_87 output and by a differential warp-emulator oracle on the host.

On most targets the GLES calls rasterize entirely on the CPU (`portablegl` with NEON acceleration where available, driven by the interpreter in `gles/src/glsl`). On GPU-capable machines the *same* app binary additionally offloads geometry to the real GPU — the engine adapter picks CPU vs GPU per draw, so no app-side change is needed:

| Machine | GPU | Shader path | Dispatch path |
|---------|-----|-------------|---------------|
| `hardwares/raspi5/` | VideoCore VII (V3D 7.1, 12 QPUs) | mesa GLSL → NIR → VIR → QPU | CSD compute shaders via `g2dd` |
| `hardwares/raspix/` (Pi 4/CM4) | VideoCore VI (V3D 4.2) | mesa GLSL → NIR → VIR → QPU | CSD compute shaders via `g2dd` |
| `hardwares/qcom/8gen3/` | Adreno 690 (a6xx) | mesa GLSL → NIR → ir3 | Adreno CP ring / IB submissions via `g2dd` |
| `hardwares/nvidia/orin.nano/` | GA10B (Ampere, 8 SMs, sm_87) | hand-written NIR → SASS → cubin | QMD launches on GR compute channels |

Because the V3D 7.1 binner cannot rasterize real primitives on BCM2712, `opengl` transforms, lights, and rasterizes geometry in **CSD compute shaders** compiled by the vendored mesa compiler, dispatched through the `g2dd` daemon (`pgl_g3d → g2dclient → g2dd → bsp_g3d → vc_pgl3d`); the Adreno and GA10B paths use the same two-pass compute-rasterizer shape on their own silicon. The GPU path is gated by `PGL_G3D=yes`, exported from the `system/make.inc` of all four machines; its two-pass compute rasterizer (a per-vertex transform pass plus a one-lane-per-triangle raster pass) makes it faster than the CPU rasterizer for scenes such as the `teapot` demo. On the Orin Nano the real `ocean` shader compiles on-board (~0.1 s) and renders fullscreen 3840×2160 at 18–23 fps through GA10B. The GPU also stays engaged across window resizes — the offload framebuffer is allocated with grow-only geometric headroom, so a drag-to-resize collapses into a handful of reallocations instead of one per event and never exhausts the kernel's contiguous shared-memory pool (which would otherwise silently latch the app back to CPU).

The `opengl` apps (`teapot`, `gears`, `3ddemo`, `matrix`, `Fireworks`, `imgui_demo`) and the `shadertoy`-style fullscreen-compute demos exercise both paths through the same GLES2/EGL front end. The machine compiler back ends are validated on the host before ever running on the device — e.g. the `nvcompiler` differential oracle (`tests/host/Makefile.host`, a sm_87 warp emulator checked against a NIR reference interpreter and nvdisasm) and the Adreno shader host builds (`adrenocompiler/tests`).

For the full per-platform GPU story (VideoCore IV/VI/VII, Adreno 690, GA10B), see the wiki chapter [27 GPU Support Across the Mainstream Platforms](docs/wiki/27-gpu.md) ([中文](docs/wiki/27-gpu.zh.md)).

### GPU Compute: Vulkan, OpenCL and KUDA

Beyond GLES, `projects/` ships three standard-API compute/graphics stacks. These stacks expose device-independent APIs. Each target selects the software or board-specific execution back ends available for that build.

#### Vulkan (`projects/vulkan`)

A **Vulkan 1.0** API stack (`libvulkan.a` + the Khronos `vulkan/` headers). SPIR-V modules are parsed and validated once at `vkCreateShaderModule`; the software device interprets them, while the GPU back end transpiles the supported subset to GLSL ES 3.10 compute shaders, compiles them with the machine's on-device compiler (`pglcompiler` + back end) and dispatches through the `g2dd` CL verbs (`bsp_cl` → V3D CSD on Raspberry Pi 5, Adreno CP on 8gen3). Graphics draws go through a generated two-pass geometry rasterizer that reproduces the CPU rasterizer pixel-exactly. Anything outside the GPU subset is **declined, never mis-compiled**, and runs transparently on the CPU; compiled programs are cached across launches. Apps: `vkteapot`, `vkmatrix`, `vkfonts`, and `vkolddisp` (a retro CRT terminal wired to `/bin/shell`); CLI tools: `vkinfo`, `vktest`.

#### OpenCL (`projects/opencl`)

An **OpenCL 1.2** API stack (`libOpenCL.a` + the `CL/` headers) exposing two devices: a CPU device running a software OpenCL-C subset VM, and, on machines whose `bsp_cl` reports hardware support, a GPU device. The GPU back end transpiles the parsed OpenCL-C AST to GLSL ES 3.10 compute (`clc_to_glsl`), compiles it on-device and runs each NDRange as one dispatch over the `g2dd` CL path; kernels outside the GPU subset fall back to the CPU device. Tools and demos: `clinfo`, `cltest`, `vector_add`, `saxpy`, `matmul`.

#### KUDA (`projects/kuda`) — CUDA-compatible driver API

**KUDA** is a CUDA-driver-API-compatible compute layer: function names use the `ku*` prefix and enums `KU_*`, while the types (`CUresult`, `CUcontext`, `CUmodule`, `CUstream`, ...), error codes and `_v2` aliases follow NVIDIA's driver API, so CUDA driver-API sources compile against it with only the API-prefix rename. The implemented scope (M0) covers init/device/context, **module loading** in formats supported by the back end, function attributes, device memory management, kernel launch, streams/events and the occupancy API; PTX JIT (compile offline with the in-house `kudacc` or `nvcc -cubin`), arrays/textures, graphics interop, unified memory and IPC are out of scope. **CUDA graphs are implemented**: the full `cuGraph*` driver-API surface plus stream capture, with explicit build, parameter snapshots, cycle refusal and instantiation; every shipped BSP fills the graph callbacks (one doorbell on GA10B, ordered replay elsewhere), and the core still returns `KUDA_ERROR_NOT_SUPPORTED` honestly for any backend without a graph path (see [wiki 32](docs/wiki/32-kuda-graph.md), [中文](docs/wiki/32-kuda-graph.zh.md)).

The library is split into a machine-independent core and per-machine BSP back ends:

- **`libkuda.a`** (`projects/kuda/libs/kuda`) — handle validation, object lifetime, launch-parameter packing, streams/events/occupancy, plus a built-in **CPU simulation back end** for supported modules in core-only builds.
- **`libkudabsp.a`** (per machine, under `hardwares/<vendor>/<hw>/system/libs/kuda`) — binary-image parsing, the device model and the hardware back end. On **Adreno 690** (`hardwares/qcom/8gen3`) modules are precompiled GLSL compute operator images (`ops.q8b`, generated from `.comp` shaders through the ir3 compiler by a host tool); launches run through the `g2dd` CL path with **deferred batching** (small launches share one driver round trip), **chained IB submissions** (one doorbell + one fence per batch) and **ring queueing**, over pooled DMA/shm device memory. This operator layer powers on-device quantized LLM inference (Q4_K GEMV): board-measured **~50 tok/s** on Llama-3.2-1B Q4_K_M and **~15.6 tok/s** on Qwen3-4B Q4_K_M (see `hardwares/qcom/8gen3/docs/q8b-kuda-gemv-optimization.md` and `q8b-kuda-test-flow.md`).
- On **Jetson Orin Nano** the `ga10b` driver consumes **sm_87 cubins** from the in-house `kudacc` compiler (or `nvcc`) and launches them through QMDs on GR compute channels (the full ACR/GSP secure-boot chain, PMU RTOS, FECS/GPCCS context switch and a `vectorAdd` cubin launch are board-verified); the cubin parser and QMD builder are shared with `projects/kuda`. A KUDA BSP (`hardwares/nvidia/orin.nano/system/libs/kuda`) wraps this driver behind the standard backend vtable, including the graph callbacks: instantiation pre-builds QMD templates per node and a graph exec replays the whole batch with one doorbell. See `hardwares/nvidia/orin.nano/docs/ga10b-3d-handover.md`.
- On **Zhihe A210** (`hardwares/zhihe/a210`), the TORQ back end binds `.torq` module operators to TORQ-Tile microkernels and other RVV implementations. It registers a compute device when user-mode RVV is available. Q4_K/Q6_K GEMV quantizes activations to INT8 at runtime, which can change logits. [A210 integration guide (Chinese)](docs/a210/README.md).
- On **SpacemiT K3** (`hardwares/spacemit/k3`), the KUDA BSP loads **kudacc-compiled `.rvk`/`.kfatbin` modules** (RV64+RVV PIC images, ABI v5 `hw_caps` probes IME2 and falls back to plain RVV) onto the 8× A100 AI cores with FDT-discovered TCM and an IME2 weight tile cache; `k3_rvk_check` verifies the operator set on board and `projects/llm` runs GGUF inference on the same images. [K3 Quickstart](hardwares/spacemit/k3/docs/QUICKSTART.md).
- On **Raspberry Pi 5** (`hardwares/raspi5`), the KUDA BSP loads **kudacc-compiled `ops.v3d` images** (V3D 7.1 QPU compute, `KVD7` format) and dispatches them as CSD control lists on VideoCore VII: a declared device model (256 threads/block, 4 SSBO bindings), grid collapse to 24 persistent workgroups for `v3d_grid_stride` kernels, pooled physically-contiguous device memory and graph replay through the same launch path. Board-verified on the Pi 5: `kuda_vec_add` ~8.99 GB/s streaming, `llm --selftest` **0 FAIL / 504 PASS** across 14 model families, quantized decode ~15.5 tok/s on a small synthetic model after the engine-side Q6_K 212-byte pad repack lifted the q6k word-load kernels from 0.43 to 1.06 GB/s (+38% decode; `LLM_Q6PAD=0` falls back) ([benchmark guide](docs/benchmark/raspi5-kuda-step-by-step.md)).
- On **Apple Mac mini M4** (`hardwares/apple/m4`), the KUDA BSP rides the GUI daemon's g2dd transport (the AGX is owned by `g2dd` from boot): kernels from the kudacc-compiled **70-kernel `ops.m4`** image register lazily into the AGX dynamic shader table, and launches batch into up to 195 chained jobs per firmware submit. Board-verified on the M4: `kuda_vec_add` CPU-twin suite PASS, and `llm` decode with bit-exact token ids at **204–206 tok/s** tg127 on a small synthetic model — 7.2× over the unoptimized baseline after the split-K GEMV / split-reduction campaign ([benchmark guide](docs/benchmark/apple-m4-kuda-step-by-step.md)).

For the implementation walkthrough (core/BSP split, CPU simulator, `ops.q8b` format, launch batching and the LLM operator set), see the wiki chapter [28 KUDA: a CUDA-Compatible Compute Layer](docs/wiki/28-kuda.md) ([中文](docs/wiki/28-kuda.zh.md)); the CUDA-compatible graph feature has its own chapter, [32 KUDA Graphs: CUDA-Compatible Launch Orchestration](docs/wiki/32-kuda-graph.md) ([中文](docs/wiki/32-kuda-graph.zh.md)).

**kudacc** (`projects/kudacc`) is the in-house, nvcc-compatible device compiler that feeds all four compute back ends: one CUDA source goes through the self-built `kfe` frontend → GLSL ES 3.10 + a `kmeta` metadata sidecar → the project's own `nvcompiler` / `adrenocompiler` / `v3dcompiler` shader back ends (or, for RISC-V, direct RV64/RVV C99 codegen + `kudacc-rv` PIC linking) → one `kfatbin` container carrying the sm_87 cubin, the Adreno image, the V3D 7.1 `v3d` image and the RV64+RVV `.rvk` entry, selected at load time by backend arch — no `nvcc`, `ptxas` or VM required. In the [earlier Orin Nano tests (§8.130)](docs/benchmark/orin-nano-step-by-step.md#orin-kudacc-prefill), multi-column Q4_K and Q6_K kernels cut 128-token prefill latency by **13.20% for Gemma-4-E4B-It** and **17.15% for Qwen3-4B-Instruct-2507** versus the previous kudacc image. Prefill reached **43.51 and 60.13 tok/s**, respectively, versus 57.77 and 88.84 tok/s for the fixed nvcc image. On the 1000-token `Count` runs, kudacc decoded at **17.91 and 27.54 tok/s** (+4.53% and +1.34% over nvcc), with byte-identical text. On raspi5 the 39-kernel `ops.v3d` subset image is **board-verified** (on-board correctness suite, `llm --selftest` 0 FAIL / 504 PASS, quantized decode ~15.5 tok/s after the grid-collapse, q4k whole-word/affine and q6k 212-byte pad-repack kernel campaigns); the Adreno side passes its loader contract, with on-device numerical parity still hardware-gated; the RV path is QEMU-verified end to end (built-in ops + 57 custom CUDA kernels at VLEN=1024/256) and board-verified on K3 by `k3_rvk_check`, with GGUF LLM inference running on the compiled modules. See the wiki chapter [31 kudacc: A Fully In-House, Cross-Platform CUDA Compiler](docs/wiki/31-kudacc.md) ([中文](docs/wiki/31-kudacc.zh.md)).

To reproduce the board-measured numbers end to end (build → SD card → boot → run the models → compare against expected results), follow the step-by-step benchmark guides: [Q8B (Qualcomm 8gen3, Adreno 690) KUDA benchmarks](docs/benchmark/q8b-kuda-step-by-step.md) ([中文](docs/benchmark/q8b-kuda-step-by-step.zh.md)), [Orin Nano (GA10B) LLM benchmarks](docs/benchmark/orin-nano-step-by-step.md) ([中文](docs/benchmark/orin-nano-step-by-step.zh.md)), [raspi5 (VideoCore VII, V3D 7.1) KUDA benchmarks](docs/benchmark/raspi5-kuda-step-by-step.md) ([中文](docs/benchmark/raspi5-kuda-step-by-step.zh.md)), [Strix Halo (Radeon 8060S, gfx1151) LLM benchmarks](docs/benchmark/amd-strix-halo-step-by-step.md) ([中文](docs/benchmark/amd-strix-halo-step-by-step.zh.md)) and [Apple M4 (AGX G16G) KUDA benchmarks](docs/benchmark/apple-m4-kuda-step-by-step.md) ([中文](docs/benchmark/apple-m4-kuda-step-by-step.zh.md)).

**Cover web pages:** [`docs/webpages/`](docs/webpages/index.html) is the data-driven cover site — a dual-entry home leading to the EwokOS screenshots gallery and the kuda/kudacc platform map above (deep-linkable at `#/kuda`): the five board cards, the build/load path, the toolset and the in-progress list are all rendered at load time from a single editable [`data.js`](docs/webpages/data.js) (not a baked image), with live GitHub repo status when online; updating the map means editing that one data file. To publish it via GitHub Pages, enable **Settings → Pages → Build and deployment → Deploy from a branch**, select `master` with the `/docs` folder, and the page will be served at `https://misazhu.github.io/ewokos/webpages/`. For a local preview, run `python3 -m http.server -d docs/webpages` and open `http://localhost:8000`.

#### PyTorch (`projects/PyTorch`) — torch-compatible inference on KUDA

**Milestone:** an inference-first, PyTorch-compatible `torch` subset runs on the CPython 3.12 port: a `libtorch.a` C core (tensor lifecycle/views, CPU ops, KUDA glue, op→kernel dispatch), a static `_torch` CPython builtin, and a pure-Python `torch`/`torch.nn`/`torch.nn.functional` package with `nn.Module`, `state_dict` and npz `save`/`load`. Operators dispatch through KUDA — the same operator family behind on-device LLM decode — with an explicit CPU fallback outside the covered set; no autograd, float32/int64 compute plus weights-only Q4_K/Q6_K quantized blobs. Verified by an 83-assertion C selftest, a 23-case guest unittest suite (`/data/test/pytorch`) and a fixed-weight MLP demo passing on both `cpu` and `kuda`. See the wiki chapter [29 PyTorch on KUDA](docs/wiki/29-pytorch.md) ([中文](docs/wiki/29-pytorch.zh.md)) and `projects/PyTorch/README.md`.

#### vLLM (`projects/vLLM`) — vLLM-compatible serving on KUDA

**Milestone:** a vLLM-compatible inference *and serving* stack runs on the CPython 3.12 port: an offline `LLM`/`SamplingParams` API, a continuous-batching `LLMEngine` with paged KV blocks (ref-counted physical blocks, copy-on-write fork for parallel sampling, optional prefix caching), GGUF / HuggingFace safetensors / npz model loading, and an OpenAI-compatible HTTP server (`GET /v1/models`, `POST /v1/completions`, `POST /v1/chat/completions`, `"stream": true` SSE). The engine, scheduler, sampler and protocol are pure Python over the torch subset; Q4_K/Q6_K projections stay quantized and dispatch to the KUDA `q4k_gemv`/`q6k_gemv` kernels. Launched as `python3 -m vllm.entrypoints.openai.api_server` (EwokOS execs only ELF, so the module form is the entrypoint — exactly as upstream vLLM). Verified by 67 host/guest engine tests, a 13-check OpenAI protocol suite driving a real subprocess server, and host→guest serving over QEMU user-net hostfwd. See the wiki chapter [30 vLLM on KUDA](docs/wiki/30-vllm.md) ([中文](docs/wiki/30-vllm.zh.md)) and `projects/vLLM/README.md`.

### Extra Software

- `projects/` holds the larger standalone projects: a web browser, the `ereader` TXT/PDF reader, `macemu` and `minivmac` Macintosh emulators, `nesemu`, `re3`, the `opengl` / `vulkan` / `opencl` / `kuda` GPU stacks, `sdl2`, `imgui`, `nx11`, `games`, `git`, `lighttpd`, `camera`, `cube`, `kllm`, `llm`, `PyTorch`, `vLLM`, `video`, and `saver`
- `hardwares/qcom/8gen3/system/bin/nputest/` provides the QCOM8GEN3 native HTP test window and `npudemo` CLI, with bundled model resources
- Some installations depend on submodules being checked out locally

## Project Components

### Kernel

The kernel source under `kernel/` includes:

- Process scheduler and ready queues
- IPC, kernel event queues, and semaphore handling
- Signal delivery and syscall dispatch
- MMU, DMA, shared memory, and kernel allocators
- SMP-related support
- Architecture-specific boot and interrupt handling

### Base User Space

The base system under `system/basic/` includes:

- Shell, login flow, and standard command-line tools
- Core services such as `init`, `core`, and `vfsd`
- Filesystem helpers and rootfs daemons
- Basic libc and utility libraries (see [C Library, Standards, and Bundled Libraries](#c-library-standards-and-bundled-libraries))

### GUI and X Stack

The graphics stack is split between `system/gui/` and `system/xwin/`:

- Display, font, graph, and audio/image support libraries
- X client libraries and input helpers
- Desktop apps and window managers
- Machine-specific display configs and init scripts

### Network Stack

The network tree under `system/network/` provides:

- Interactive tools such as `ssh`, `scp`, `ping`, and `host`
- Network daemons such as `sshd`
- Additional services and drivers wired in through machine-specific system trees

## C Library, Standards, and Bundled Libraries

EwokOS ships its own C library, `libewoksys`, instead of relying on a hosted libc. It provides ISO C standard headers plus a POSIX-like API subset, layered over the cross-toolchain runtime (`newlib` + `libgloss`), with `openlibm` for math and `softfloat` for software floating point on ARM32.

The default link group is declared per architecture in `system/platform/<arch>/make.rule`:

```make
# AArch64 / x86
EWOK_LIBC = --start-group -lewoksys -lc -lgloss --end-group
# ARM32 additionally links the software FP runtime
EWOK_LIBC = --start-group -lewoksys -lc -lgloss -lsoftfloat --end-group $(LIBGCC)
```

### libc Source Layout

- `system/basic/libc/libewoksys/` — the native EwokOS C library: standard headers, POSIX-like implementations, and the EwokOS system API (IPC, VFS, devices, shared memory, processes, logging)
- `system/basic/libc/libgloss/` — toolchain syscall glue (`_open`, `_close`, `_read`, `_write`, `_lseek`, `_stat`, `_fstat`, `_sbrk`, `_kill`, `_fork`, `_wait`, `_getpid`, `_gettimeofday`, `_isatty`, ...)
- `system/basic/libc/softfloat/` — software floating-point / `aeabi` runtime helpers used on ARM32 (`-mfloat-abi=softfp`)

### Supported Standards

**ISO C (C90/C99 subset)** — provided by the `libewoksys` headers:
`<stdio.h>`, `<stdlib.h>`, `<string.h>`, `<strings.h>`, `<ctype.h>`, `<math.h>`, `<assert.h>`, `<errno.h>`, `<setjmp.h>`, `<time.h>`, `<float.h>`, `<inttypes.h>`, `<stdarg.h>`, `<stddef.h>`, `<wchar.h>`, `<malloc.h>`.

**POSIX-like API** — a practical subset oriented at embedded and system programming:

| Area | Headers | Representative APIs |
|------|---------|---------------------|
| Process & files | `<unistd.h>`, `<fcntl.h>`, `<dirent.h>`, `<sys/stat.h>`, `<sys/wait.h>` | fork/exec family, `getpid`/`getuid`/`getgid`, `dup`/`dup2`/`dup3`, `pipe`, `getcwd`/`chdir`, `fsync`, `truncate`/`ftruncate`, `sysconf`, `daemon`, `wait` |
| Memory | `<sys/mman.h>`, `<malloc.h>` | `mmap`/`munmap` with `PROT_*` / `MAP_*` flags |
| Signals | `<signal.h>` | signal handlers and delivery |
| Threads | `<pthread.h>`, `<semaphore.h>` | mutexes, condition variables, rwlocks, barriers, keys, `pthread_once`, attributes, cancel/detach/join, POSIX semaphores |
| Terminal, I/O multiplexing & scheduling | `<termios.h>`, `<sched.h>`, `<poll.h>`, `<sys/select.h>` | termios control, `poll`/`select` readiness, `sched_yield` |
| Shared memory & IPC | `<sys/shm.h>`, `<sys/ipc.h>` | `shmget`/`shmat`/`shmdt`/`shmctl` |
| System info & scatter/gather I/O | `<sys/ioctl.h>`, `<sys/uio.h>`, `<sys/utsname.h>`, `<sys/resource.h>`, `<sys/statvfs.h>`, `<sys/time.h>`, `<sys/times.h>` | `ioctl`, `readv`/`writev`, `uname`, resource/`statvfs` queries, time-of-day |
| Misc utilities | `<getopt.h>`, `<glob.h>`, `<fnmatch.h>`, `<libgen.h>`, `<err.h>` | argument parsing, globbing, pattern matching, path helpers |
| Dynamic loading | `<dlfcn.h>`, `<dl/dl.h>` | `dlopen`/`dlsym`/`dlclose`/`dlerror`/`dladdr`, plus the EwokOS host-ABI extensions `dl_host_publish`/`dl_host_lookup`/`dl_host_abi_version` (AArch64) |

**BSD Sockets** — via the `socket` library (`system/network/libs/socket`):
`<sys/socket.h>`, `<netinet/in.h>`, `<arpa/inet.h>`, `<netinet/if_ether.h>`, `<netinet/ether.h>`, with `socket`, `bind`, `listen`, `accept`, `connect`, `send`/`recv`, `sendmsg`/`recvmsg`, `shutdown`, `socketpair`, `getsockname`/`getpeername`, `gethostbyname`, and `inet_addr`/`inet_ntoa`/`inet_pton`/`inet_ntop`.

**C++** — `libcxx` (C++ runtime support) plus `libewokstl`, a lightweight STL subset:
`string`/`wstring`, `vector`, `list`, `deque`, `queue`, `stack`, `set`, `map`, `unordered_set`, `unordered_map`, `algorithm`, `iterator`, `functional`, `memory`, `tuple`, `utility`, `iostream`/`sstream`/`fstream`, and the header-only `object++` (`UniObject`) helper.

> The libc favors a compact, embedded-appropriate subset. A few hosted-libc features are intentionally absent or simplified — for example `errno` is a single global variable with no thread-local storage; `vprintf` is a thin wrapper over `vfprintf(stdout, ...)`.

### Commonly Bundled Libraries

Beyond libc, the tree builds a set of static libraries grouped under `system/*/libs`:

| Library | Location | Purpose |
|---------|----------|---------|
| `ewoksys` | `system/basic/libc/libewoksys` | Native EwokOS system API: IPC, VFS/vdevice, processes, shared memory, DMA, logging (`slog`/`klog`), timers, sessions |
| `openlibm` | `system/basic/libs/openlibm` | Math library (`-lopenlibm`) |
| `zlib` | `system/basic/libs/zlib` | Deflate compression (`-lz`) |
| `tinyjson` | `system/basic/libs/tinyjson` | Minimal JSON parser/builder |
| `sd` / `ext2` / `ext3` / `fat32` | `system/basic/libs/*` | Storage and filesystem readers/writers |
| `elf` | `system/basic/libs/elf` | ELF parsing/loading |
| `dl` | `system/basic/libs/dl` | Runtime dynamic loader: POSIX `dlopen`/`dlsym`/`dlclose` plus the generated host ABI export table (`-ldl`) |
| `gpio` / `usb` | `system/basic/libs/*` | GPIO and USB helper libraries |
| `socket` | `system/network/libs/socket` | BSD sockets client API |
| `wolfssl` | `system/network/libs/wolfssl` | TLS/SSL |
| `libwebsockets` | `system/network/libs/libwebsockets` | WebSocket client/server |
| `libtinyhttpsc` | `system/network/libs/libtinyhttpsc` | Tiny HTTPS client |
| `ntpc` | `system/network/libs/ntpc` | NTP client |
| `graph` / `g2dclient` | `system/gui/libs/*` | 2D framebuffer graphics and 2D-acceleration client |
| `display` / `displayman` | `system/gui/libs/*` | Display service client libraries |
| `font` / `freetype` / `libiconbuf` | `system/gui/libs/*` | Font rendering (bitmap + FreeType) |
| `libpng` / `libjpeg` / `libgif` / `libtga` / `libsvg` | `system/gui/libs/*` | Image codecs |
| `libogg` / `libvorbis` / `minimp3` | `system/gui/libs/*` | Audio codecs |
| `textgrid` / `gterminal` | `system/gui/libs/*` | Text grid and terminal emulation |
| `keyb` / `mouse` | `system/gui/libs/*` | Keyboard and mouse input clients |
| `x` / `x++` / `widget++` | `system/xwin/libs/*` | X-like window system client libs (C, C++, widget toolkit) |

The graphics and window-system groups are also declared in `make.rule` as `EWOK_LIB_GRAPH` and `EWOK_LIB_X`, so applications can link them as a unit.

## Dynamic Library Support (dlopen)

EwokOS links every program statically, so there is no `ld.so` and no ELF interpreter. Runtime dynamic loading is provided instead as an explicit **plugin** facility: `dlopen()` loads an `ET_DYN` shared object built with `-fPIC -shared`, relocates it against the host's exported ABI, and returns an opaque handle. It is implemented and boot-verified on **AArch64** (`porting.qemu`); the kernel anonymous-mapping window that enforces W^X exists only under `#ifdef __aarch64__`, and other architectures fall back to heap emulation without per-page permissions.

Three pieces cooperate:

- **Kernel** (`kernel/kernel/src/svc.c`, `kernel/kernel/src/mm/mmu.c`, `kernel/kernel/include/mm/mmu.h`)
  - `SYS_CACHE_SYNC` cleans the D-cache to PoU and broadcasts an I-cache invalidate, because EL0 cannot run `dc civac` / `ic ivau` itself (`SCTLR_EL1.UCI` is left clear). Without it, freshly-copied plugin code could never be fetched.
  - `SYS_MMAP_ANON` / `SYS_MPROTECT` / `SYS_MUNMAP` draw from a per-process 256 MB anonymous window (`DL_WINDOW_*`, 64 KB slots) with real per-page permissions, so a plugin's text is mapped read-only-and-execute and its data read-write — true **W^X**. The window is released on process exit, including abnormal exit, in `proc_funeral`.
- **`libdl`** (`system/basic/libs/dl`) — the user-space ELF dynamic loader: `ET_DYN` parsing, the mandatory `DT_HASH` symbol table, `R_AARCH64_RELATIVE`/`GLOB_DAT`/`JUMP_SLOT` relocations, `DT_NEEDED` dependency loading, `.init_array`/`.fini_array` ctor/dtor ordering, reference counting, `dlerror`, and `dladdr`.
- **Host ABI table** (`system/basic/libs/dl/gen_export.sh`) — because a static `ET_EXEC` has no `.dynsym` (`--export-dynamic` is a no-op), the host's exportable surface is generated at build time by `nm`-ing the `EWOK_LIBC` archives into a sorted, **strongly-referenced** table (`__ewok_dl_abi[]`, ~730 symbols). Application-owned symbols are added at runtime with `dl_host_publish()`.

libc routes `mmap`/`mprotect`/`munmap`/`getpagesize` to the new syscalls, falling back to the heap emulation when the window is absent.

### Using it

A plugin is a normal `-fPIC` shared object; the host links `EWOK_LIB_DL` (`-ldl $(EWOK_LIBC)`) and installs plugins into the rootfs `/lib` (the loader's default search path is `/lib:/usr/lib:/system/lib`):

```c
#include <dlfcn.h>

void* h = dlopen("/lib/libdemo.so", RTLD_NOW);
int (*fn)(int) = (int (*)(int))dlsym(h, "demo_entry");
if(fn) fn(42);
dlclose(h);
```

Two deliberate deviations from glibc/musl: `RTLD_LAZY` is accepted but binding is always eager, and `RTLD_NEXT` is refused by `dlsym()` (`RTLD_DEFAULT` works). `dlerror()` is per-process rather than per-thread.

The `bin/dltest` app is a boot-time self-test that exercises the whole stack — host ABI, absolute/soname/`DT_NEEDED` loading, cross-object relocation, ctor/dtor ordering, refcounting, `dladdr`, error paths, eight simultaneous objects with slot release/reuse, and a `wxfault` mode that provably takes a data abort when writing to a plugin's read-only text. On `porting.qemu` it reports **94 checks, 0 failures**.

For the full mechanism, see the wiki chapter [25 Runtime Dynamic Loading (dlopen)](docs/wiki/25-dlopen.md) ([中文](docs/wiki/25-dlopen.zh.md)).

## Host Requirements

At minimum you need:

- `make`
- A matching cross toolchain for the architecture you want to build
- QEMU for emulator targets
- `e2tools` and `mke2fs` or `e2fsprogs` for ext2/ext3 image creation

### Typical Linux Packages

```bash
sudo apt-get install make qemu-system-arm qemu-system-aarch64 qemu-system-misc e2tools e2fsprogs
```

On macOS, install the same categories of tools with Homebrew or another package manager, plus the cross compilers required for the target architecture.

## Quick Start with `porting.qemu`

`porting.qemu/` is the easiest place to start because it runs entirely in QEMU and has the most complete out-of-the-box development flow.

### 1. Build the Root Filesystem

```bash
cd porting.qemu/system
make x
make sd
```

This stages the root filesystem under `system/build_aarch64/virt/rootfs/` and creates `root_aarch64.img` under `porting.qemu/system/`. The image is ext3 by default; pass `FS=ext2` or `FS=ext4` to `make sd` for an ext2/ext4 image instead.

### 2. Build the Kernel

```bash
cd porting.qemu/kernel
make
```

The default `porting.qemu` configuration is:

- `ARCH=aarch64`
- `SMP=yes`
- `PAGE_SIZE=16k`

Recent kernel work also adds `64k` page support for AArch64-oriented ports.

### 3. Run in QEMU

```bash
cd porting.qemu/kernel
make run
```

The current QEMU recipe includes:

- RAM framebuffer output
- VirtIO block storage
- VirtIO network
- VirtIO tablet and keyboard devices
- VirtIO sound
- 9P host sharing mounted as `hostshare`
- Optional host forwarding through `QEMU_HOSTFWD` or `QEMU_NETDEV`

### 4. Log In

Default users from `system/basic/etc/passwd`:

| User | Password |
|------|----------|
| `root` | `root` |
| `misa` | `misa` |
| `guest` | empty |

## Useful Build Targets

### `porting.qemu/system`

```bash
make basic    # base userland only
make network  # base userland + networking
make gui      # framebuffer GUI stack
make x        # full desktop stack
make projs    # build the projects/ apps (after the system build)
make projs vulkan opengl  # build only the named projects
make dev      # build the devtools/ native toolchain (after the system build)
make sd       # generate ext3 rootfs image (FS=ext2 / FS=ext4 supported)
make clean
make clean projs          # clean only projects/, keep the system build
make clean projs vulkan   # clean only the named projects
make clean dev            # clean only devtools/, keep the system build
```

### `porting.qemu/kernel`

```bash
make          # build the kernel image
make asm      # generate kernel assembly listing
make run      # boot QEMU with GUI
make run-headless
make run-gui  # same as make run (explicit GUI form)
make run-gui-hvf  # GUI run accelerated with QEMU HVF (host CPUs)
make runasm   # boot with instruction tracing
make debug    # QEMU paused with GDB server on :26000
make debugasm
make gdb
```

### Common Variants

```bash
# Build a 32-bit ARM virt rootfs and kernel
cd porting.qemu/system && make ARCH=arm x && make ARCH=arm sd
cd ../kernel && make ARCH=arm && make ARCH=arm run

# Force a specific QEMU display backend
QEMU_DISPLAY_OPTS=cocoa make run

# Customize host forwarding
QEMU_HOSTFWD='hostfwd=tcp:127.0.0.1:2022-:22' make run
```

## Working with Other Targets

Most machine ports follow the same pattern:

1. Build the target root filesystem in `hardwares/<target>/system`
2. Generate the ext2/ext3 image or board-specific storage image
3. Build the kernel in `hardwares/<target>/kernel`
4. Run in QEMU or deploy to SD card, eMMC, or board storage as appropriate

For SD-card-oriented flows, see `hardwares/README.md` and the per-target recipes under `hardwares/*/system`.

## Source Reading Guide

If you want to understand the codebase quickly, start here:

1. `kernel/kernel/src/` for scheduler, process state, IPC, signals, and VM
2. `kernel/platform/` for boot, interrupts, and MMU differences by architecture
3. `system/basic/sys/` for `init`, `core`, and `vfsd`
4. `system/gui/` and `system/xwin/` for graphics, desktop, and X client APIs
5. `system/network/` for daemons, tools, and protocol support
6. `porting.qemu/` for the simplest full boot path
7. `hardwares/raspix/` and `hardwares/raspi5/` for the most active hardware bring-up work

## Documentation

- Wiki chapter [29 PyTorch on KUDA](docs/wiki/29-pytorch.md) ([中文](docs/wiki/29-pytorch.zh.md)) — the PyTorch-compatible inference subset milestone on the KUDA compute layer
- Wiki chapter [30 vLLM on KUDA](docs/wiki/30-vllm.md) ([中文](docs/wiki/30-vllm.zh.md)) — the vLLM-compatible serving subset milestone: continuous batching, paged KV cache and an OpenAI-compatible HTTP server on the microkernel
- Wiki chapter [31 kudacc: A Fully In-House, Cross-Platform CUDA Compiler](docs/wiki/31-kudacc.md) ([中文](docs/wiki/31-kudacc.zh.md)) — one CUDA source to sm_87 + Adreno 690 + V3D 7.1 + RV64+RVV/IME2 + AMD gfx1151 + Apple9 `ops.m4` binaries with no NVIDIA toolchain; GA10B board-verified bit-exact operator parity, raspi5 board-verified `ops.v3d` (0 FAIL / 504 PASS selftest, q6k pad repack +38% decode), RV path QEMU- and K3-board-verified, Apple M4 board-verified decode (204–206 tok/s after the split-K/split-reduction campaign)
- Wiki chapter [32 KUDA Graphs: CUDA-Compatible Launch Orchestration](docs/wiki/32-kuda-graph.md) ([中文](docs/wiki/32-kuda-graph.zh.md)) — the CUDA-graph surface on KUDA: explicit build and stream capture, instantiation pre-building GA10B QMD templates for one-doorbell batch replay, in-order replay through each BSP's own dispatch on Adreno 690 / SpacemiT K3 / A210 TORQ / raspi5 V3D, and an honest `NOT_SUPPORTED` from the core for any backend without a graph path; host + sanitizer verification, raspi5 graph replay board-verified
- [A210 CPU RVV with TORQ-Tile (Chinese)](docs/a210/README.md) covers setup, boot from RAM, and model validation.
- Step-by-step board benchmark guides under `docs/benchmark/` — build → SD card → boot on the board → run the on-device LLM benchmarks → compare against expected results, with pitfalls and diagnostics collected in a dedicated chapter:
  - [Q8B (Qualcomm 8gen3, Adreno 690) KUDA benchmarks](docs/benchmark/q8b-kuda-step-by-step.md) ([中文](docs/benchmark/q8b-kuda-step-by-step.zh.md))
  - [Orin Nano (GA10B) LLM benchmarks](docs/benchmark/orin-nano-step-by-step.md) ([中文](docs/benchmark/orin-nano-step-by-step.zh.md))
  - [raspi5 (VideoCore VII, V3D 7.1) KUDA benchmarks](docs/benchmark/raspi5-kuda-step-by-step.md) ([中文](docs/benchmark/raspi5-kuda-step-by-step.zh.md))
  - [Strix Halo (Radeon 8060S, gfx1151) LLM benchmarks](docs/benchmark/amd-strix-halo-step-by-step.md) ([中文](docs/benchmark/amd-strix-halo-step-by-step.zh.md))
  - [Apple M4 (AGX G16G, Apple9) KUDA benchmarks](docs/benchmark/apple-m4-kuda-step-by-step.md) ([中文](docs/benchmark/apple-m4-kuda-step-by-step.zh.md))
- `porting.qemu/` and `hardwares/*/` for target-specific build files
- `kernel/platform/` and `system/platform/` for architecture and build rules
- `hardwares/README.md` and per-target `docs/` trees for board notes and screenshots

## Notes on Submodules

This repository may rely on submodules depending on your checkout state. The current `.gitmodules` file references trees such as:

- `hardwares`
- `projects`

If a directory mentioned in the documentation is missing locally, initialize submodules before building or exploring the full software set.

## Contributing

Contributions are welcome. Bug reports, platform notes, board bring-up findings, documentation improvements, and pull requests are all useful.

## License

This project is licensed under the terms in `LICENSE`.
