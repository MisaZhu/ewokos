# EwokOS OS Tutorial: From Zero to Your Own Operating System

> Language: **English** | [中文](README.zh.md)

This is a tutorial written for readers with **absolutely no operating-system background**.
We start from "what an OS actually is" and, step by step, read and build every part of
EwokOS with our own hands — ending with a system you helped build, running in QEMU or
on real hardware.

EwokOS is a real, runnable microkernel operating system **written entirely from scratch** — not a
fork or modification of Linux or any other existing OS — and **built for edge computing in the AI
era**. It is adapted to a wide range of platforms (ARM32 / AArch64 / RISC-V / x86: QEMU, Raspberry Pi
families, Qualcomm 8gen3, NVIDIA Jetson Orin Nano, handhelds, and more), with a modest, clearly
structured codebase — an ideal learning vehicle. Every code walkthrough in this tutorial maps
directly onto real source files in this repository; there are no toy examples.

**→ [EwokOS live cover](https://misazhu.github.io/ewokos/webpages/)** — a data-driven cover with two entries: screenshots of the running system, and the kuda/kudacc platform map (Part 6): five BSPs, four compiler backends, the build/load path and the toolset on top.

## Introduction: Operating Systems Are Not That Hard

Many people say OS development is hard. What is actually hard is the *span*: between
"can write hello world" and "can read a real kernel" there is a huge gap. This tutorial
slices that gap into small steps, each with a visible result: first print, first
interrupt, first crossing into userland, first two processes taking turns... You will
gradually realize that an interrupt is just a table of function pointers, virtual
memory is just a translation table, a system call is just a controlled jump, and fork
is just copying a data structure.

The tutorial has a **hands-on main line**: eight milestones ("eight code sets"),
evolving from bare-metal UART printing all the way to a mini microkernel with
multi-processing, communication, and reproduction — each one mapping to the real
EwokOS implementation:

| Set | Milestone | Chapters |
|---|---|---|
| #1 | Bare-metal UART printing: nothing beats seeing it run the first time | [03](03-baremetal.md) |
| — (deep dive) | First contact with ARM instructions and the board; don't hesitate, assembly is really simple; mixing C and asm, argument passing; first reading of a device interface (UART) and its registers | [03](03-baremetal.md) |
| #2 | Interrupts and clocks: the heartbeat that brings an OS to life | [06](06-interrupt.md) |
| #3 | Memory and addresses: the meaning and implementation of virtual addresses; ARM execution states and privileges | [05](05-mmu.md), [04](04-exception.md) |
| — (the crossing) | A magical journey through space-time: from kernel mode into userland, and what happens on the way | [04](04-exception.md) (§4.6) |
| #4 | The OS's first child: the three essentials of a process and its creation | [07](07-process.md) (§7.1–7.2) |
| #5 | The wormhole through space-time: system calls; interrupts vs system calls | [08](08-syscall.md) |
| #6 | The hand of God: process run states, timer interrupts, and scheduling | [07](07-process.md) (§7.3–7.5), [06](06-interrupt.md) |
| #7 | The essence of a microkernel: how IPC works, data-exchange efficiency, communication as service | [09](09-ipc.md) |
| #8 | Life multiplies: fork fission, the parent/child parting of ways, copy-on-write | [07](07-process.md) (§7.6) |

## Roadmap

```
Part 1  Getting started (concepts + environment + first bare-metal program + assembly primer)
   │
Part 2  The kernel (exceptions → memory → interrupts → processes → system calls → IPC → Capability)
   │
Part 3  Userland (filesystem → init/shell → writing your own apps)
   │
Part 4  The full system (graphics → building images → flashing real hardware)
   │
Part 5  The ewokos library series (ecosystem overview → libc → common libs → extra libs → dlopen)
   │
Part 6  GPU & compute (platform GPU support → the KUDA CUDA-compatible layer → PyTorch on KUDA → vLLM serving on KUDA → SGLang RadixAttention serving on the vLLM subset → the in-house kudacc compiler → KUDA graphs)
```

## Table of Contents

### Part 1: Getting Started

| Chapter | Contents | You will gain |
|------|------|----------|
| [01 Meet the Operating System](01-intro.md) | What/why an OS, microkernel vs monolithic, why write a microkernel, the EwokOS source map | A mental model of the whole system |
| [02 Setting Up the Environment](02-setup.md) | Cross toolchain, QEMU, optional hardware prep (board / SD card / USB-TTL wiring), first build and run | Seeing EwokOS boot for the first time |
| [03 The First Bare-Metal Program](03-baremetal.md) | Board boot process, MMIO, a hand-written UART program; ARM instructions and registers, mixing C and assembly | Code set #1: your very first line of kernel code |

### Part 2: The Kernel

| Chapter | Contents | Source |
|------|------|----------|
| [04 CPU Privilege Levels & Exceptions](04-exception.md) | EL0–EL3, the exception vector table, context saving, crossing from kernel mode to userland | `kernel/platform/aarch64/arch/v8/boot.S`, `interrupt.S` |
| [05 Memory Management & the MMU](05-mmu.md) | The meaning of virtual memory, page tables, the kernel memory layout, physical page allocation | `kernel/kernel/src/mm/` |
| [23 Cache Maintenance](23-cache.md) | Why caches break coherence; clean/invalidate/flush, PoC/PoU, by-set-way vs by-VA; the portable cache API and its AArch64/ARMv7/x86 implementations; TLB/ASID, code-load and DMA handoff; SMP broadcast | `kernel/platform/<arch>/arch/<ver>/system_arch.c`, `system.S` |
| [06 Interrupts & Timers](06-interrupt.md) | Board interrupt sources, the four-step interrupt handling, the clock heartbeat | `kernel/kernel/src/irq.c`, `interrupt.c`, `kernel/platform/<arch>/arch/common/src/irq.c` |
| [07 Processes & the Scheduler](07-process.md) | The three essentials of a process, creating the first process, context switch, scheduling, fork and copy-on-write | `kernel/kernel/src/proc.c`, `schedule.c` |
| [08 System Calls](08-syscall.md) | Why system calls exist, `svc #0`, dispatching, syscalls vs interrupts | `kernel/kernel/src/svc.c` |
| [09 IPC: Inter-Process Communication](09-ipc.md) | How IPC works, data-exchange efficiency, synchronous RPC, communication as service | `kernel/kernel/src/ipc.c` |
| [21 The Capability Permission Model](21-capability.md) | Capability tickets, the cnode, kernel checkpoints, mint/grant delegation, the declarative `/etc/cap.json` policy | `kernel/kernel/src/cap.c`, `system/basic/sys/init/cap_policy.c` |
| [33 RCU-lite and the Big Kernel Lock](33-rcu.md) | Why a microkernel keeps the BKL (Amdahl view, where it bites); the RCU-lite grace period for process reclamation, acquire/release task-table publication, and the expedited rendezvous that unlocks SMP page compaction | `kernel/kernel/src/rcu.c`, `kernel/kernel/src/proc.c`, `kernel/kernel/src/mm/kalloc.c` |

### Part 3: Userland

| Chapter | Contents | Source |
|------|------|----------|
| [10 Filesystems & Storage](10-filesystem.md) | SD card driver, ext2, the VFS daemon, overwrite/truncate and cache coherence | `kernel/lib/ext2/`, `system/basic/sys/vfsd/` |
| [11 Boot Flow: init and the shell](11-init.md) | The init process, `.rd` boot scripts, terminal sessions | `system/basic/sys/init/init.c` |
| [12 Writing Your Own Apps](12-apps.md) | The userland build system; write a command of your own and run it | `system/basic/bin/` |

### Part 4: The Full System

| Chapter | Contents | Source |
|------|------|----------|
| [13 Graphics & the Window System](13-graphics.md) | Framebuffer, the graphics library, an X-style window system | `system/gui/`, `system/xwin/` |
| [20 The xwm Window Manager](20-xwm.md) | Mechanism/policy separation, the xwm↔xserverd IPC protocol, shared-memory decoration rendering, writing your own WM | `system/xwin/xwm/`, `system/xwin/libs/x/src/xwm.c` |
| [22 The xserverd Compositor: Rendering Flow & Dirty Regions](22-xserverd-render.md) | The shared-memory UPDATE handshake, two-level dirty flags, `x_repaint` step by step, `draw_win` composite paths, dirty-rect packing and flush, cursor/drag fast paths | `system/xwin/drivers/xserverd/` |
| [14 Images & Flashing to a Pi](14-raspi-image.md) | SD card images, partitioning, flashing, booting real hardware (Raspberry Pi as the worked example) | `tools/makesd.sh`, `tools/bootfs/` |
| [15 Debugging & the Road Ahead](15-debug.md) | GDB debugging, the logging stack, what to do next | — |

### Part 5: The EwokOS Library Ecosystem (the ewokos series)

A standalone "series" dedicated to the EwokOS libraries: from libc (the C runtime)
to the assorted common libraries. When you want to write a real application, or
wonder "which library do I use for X", look here.

| Chapter | Contents | Source |
|------|------|----------|
| [16 Library Ecosystem Overview](16-libs-overview.md) | Why the libraries are self-built, the five-layer map, the directory layout, `EWOK_LIBC`/`EWOK_LIB_GRAPH`/`EWOK_LIB_X` linking, the build & install flow | `system/platform/*/make.rule` |
| [17 The EwokOS libc](17-libc.md) | The C-runtime puzzle: newlib + libgloss + libewoksys + openlibm + softfloat; the full call chain of `printf`; errno | `system/basic/libc/` |
| [18 Common Libraries](18-libs.md) | Quick reference for base/graphics/window/network libraries; an "I want to do X → use library Y" table | `system/*/libs/` |
| [19 Extra Libraries](19-extra-libs.md) | Optional libraries in `projects` (SDL2/litehtml/portablegl/imgui/ffmpeg/widget++ extended widgets); the former `sw.extra` is gone — curses is now a core gui library | `projects/` |
| [25 Runtime Dynamic Loading (dlopen)](25-dlopen.md) | Why a static OS has no `ld.so`; the three-piece design — kernel anonymous window with real W^X + cache-sync syscall, the `libdl` ELF loader, and the build-time host ABI table; object graph, scope & search path; building a plugin; the `dltest` self-test | `system/basic/libs/dl/`, `kernel/kernel/src/mm/mmu.c` |

### GUI Toolkit: Widget++, Tailwind CSS and EWUI Kit

| Chapter | Contents | Source |
|------|------|----------|
| [35 Widget++, Tailwind CSS and the EWUI Builder: Application and Core Control Development](35-widget-tailwind.md) | Architecture of the native C++ GUI toolkit (`Widget`/`Container`/`RootWidget`/`WidgetWin`), the Tailwind style engine (`Style::resolve`, utilities, state variants, theme), the EWUI declarative `Element` builders (`Widget/Ewui.h`, all factories), layout/clipping/`ScrollView`, a tutorial for every pre-EWUI-Kit control (Label, Button/LabelButton/RoundButton, EditLine, Checkbox, Radio/RadioGroup, Toggle/ToggleGroup, SwitchButton, Slider, Progress, NumberInput, OtpInput, Pagination, Tabs/Tab, Accordion/AccordionItem, Collapsible, Avatar/AvatarGroup, Link, Canvas, Toolbar*, TitleBar, Toast/ToastStack, List/Tree/Grid/Columns, Image, Text/RichText, Markdown, Splitter/Split/Stage/SpriteAnim, WidgetEx dialogs/popups/menus/ComboBox/LayoutWin), events/focus/overlays/timers, writing custom widgets, sample apps and troubleshooting | `system/xwin/libs/widget++/`, `projects/ewuikit/` |
| [36 EWUI Kit Component Reference and Development Tutorial](36-ewui-kit.md) | All 59 Tailwind-styled EWUI Kit components (`ewuikit/Kit.h`, `libs/ewuikit/src/KitBasic.cc`, `KitForm.cc`, `KitLayout.cc`): vector icons, basic display components, form components (Select/Combobox/Calendar/DatePicker overlays, FormItem, Settings, Questionnaire), layout components (ItemList/VirtualList, Table/DataTable, TreeView, Dock, GridLayout, Carousel, Resizable, Chart, Plot) and advanced components (MessageScroller, Notification, DialogBox/AlertDialogBox/Sheet modals, MenuList, DropdownButton, CommandPalette, Popover/HoverCard, Tooltip, FocusTrap, ThemeSwitcher, Editor); shared conventions, composite page example, `ewuiKitDemo` walkthrough and extension guide | `projects/ewuikit/` |

### Part 6: GPU & Compute

The graphics stack of [13](13-graphics.md) goes deeper here: how one user-space
stack drives four real GPU families, how a CUDA-compatible compute layer
runs LLM inference on a phone-class GPU, how a PyTorch-compatible torch
subset brings framework-level inference to the same layer, how a
vLLM-compatible serving subset and an SGLang-compatible RadixAttention
layer turn that inference into batching HTTP services, how an
in-house compiler turns one CUDA source into binaries for two GPU families,
and how CUDA-compatible graphs orchestrate whole launch batches with one
doorbell.

| Chapter | Contents | Source |
|------|------|----------|
| [27 GPU Support Across the Mainstream Platforms](27-gpu.md) | One daemon/IPC shape for VideoCore IV/VI/VII, Adreno 690 and GA10B; zero copy, sticky honest CPU fallback, cache discipline; per-machine shader compilers and `PGL_G3D`; what is board-verified on each platform | `system/gui/drivers/g2dd/`, `hardwares/*/system/libs/{videocore,adreno,ga10b,*compiler}` |
| [28 KUDA: a CUDA-Compatible Compute Layer](28-kuda.md) | The `ku*`/`KU_*` driver-API subset (M0); core/BSP split and link contract; module/launch walkthrough; the built-in CPU simulator; the Adreno 690 `ops.q8b` backend with deferred batching and LLM operator set (42 kernels incl. qwen35/qwen4exp shaders); the GA10B, SpacemiT K3 RVV, raspi5 VideoCore VII (`ops.v3d`) and AMD Strix Halo gfx1151 (g2dd-transport, GUI-coexisting, `sys_dma` device memory) BSP paths; measured decode throughput | `projects/kuda/libs/kuda/`, `hardwares/{qcom/8gen3,nvidia/orin.nano,spacemit/k3,raspi5,amd/strix.halo}/system/libs/kuda/` |
| [29 PyTorch on KUDA: An Inference-First torch Subset](29-pytorch.md) | **Milestone**: the `torch`/`torch.nn` inference surface (libtorch.a C core + static `_torch` builtin + pure-Python package) dispatching through KUDA on the CPython 3.12 port; host-master tensors plus device-only storages for device-resident models, npz save/load, weights-only Q4_K/Q6_K dtypes, deviations from upstream; build/run and the 109-assertion C selftest + 23-case guest suite; 8gen3 real-board run with the portable CPU-sim backend (re-verified 2026-12-26) and Strix Halo real-GPU board verification | `projects/PyTorch/`, `projects/python/3.12/` |
| [30 vLLM on KUDA: A vLLM-Compatible Serving Subset](30-vllm.md) | **Milestone**: the vLLM serving surface (`LLM`/`SamplingParams` offline API, continuous-batching engine with paged KV blocks + CoW + prefix caching, GGUF/HF/npz loading with device-resident chunked upload + device KV on KUDA devices, OpenAI-compatible HTTP server with SSE) in pure Python over the torch subset; build/run and the 82-test host / 67-test guest suites + 13-check OpenAI protocol test | `projects/vLLM/` |
| [34 SGLang on the vLLM Subset: RadixAttention Serving on EwokOS](34-sglang.md) | **Milestone**: the SGLang serving surface (RadixAttention page-granular radix-tree KV prefix cache with lock refs + LRU eviction + dedup, cache-aware LPM scheduler with chunked prefill and retract preemption, `sglang.Engine` offline API reporting `cached_tokens`, `python3 -m sglang.launch_server` with native `/generate` + OpenAI routes and SSE) in pure Python importing the vLLM subset — no C module of its own; build/run and the 39-test host/guest suites + 16-check HTTP protocol test, guest server verified host→guest over QEMU hostfwd and host→board on real 8gen3 hardware (39-test suite + 17-check HTTP, portable CPU-sim backend; re-verified 2026-12-26 after the vfs/sdfsd/shell fixes), and on AMD Strix Halo with the real GPU (39-test suite OK in 0.94 s, GUI live, g2dd-transport KUDA BSP; device-resident 1B GGUF e2e + HTTP `/generate` matching the native reference, 43 MB python heap) | `projects/SGLang/` |
| [31 kudacc: A Fully In-House, Cross-Platform CUDA Compiler](31-kudacc.md) | **In development, GA10B, raspi5, Adreno 690 & AMD Strix Halo board-verified**: one CUDA source → sm_87 cubin + Adreno 690 `ops.q8b` + V3D 7.1 `ops.v3d` + RV64/RVV rvk + AMD gfx1151 `ops.gfx1151` (standalone, LLVM AMDGPU device path) through an in-house frontend (`kfe`) → GLSL ES 3.10 + `kmeta` sidecar (the RV branch emits RVV C instead) → per-target backends → `kfatbin`; the unified-compilation architecture, one parameter ABI for every target, gridDim/blockDim without a format bump, what "fully in-house" honestly means; build/test, the GA10B bit-exact operator parity (~19 tok/s LLM), the raspi5 board-verified 39-kernel `ops.v3d` (0 FAIL / 504 PASS selftest, ~15.5 tok/s decode after the q6k 212-byte pad repack), the QEMU- and K3-board-verified RV path, and the kcaps capability-declaration / fail-closed coverage design | `projects/kudacc/`, `projects/kuda/libs/kuda/src/kfatbin.h` |
| [32 KUDA Graphs: CUDA-Compatible Launch Orchestration](32-kuda-graph.md) | The CUDA-graph surface on top of M0: the `CUgraph`/`CUgraphExec`/`CUgraphNode` object model, explicit build with parameter snapshots and cycle refusal, stream capture at the single launch entry with event fork/join, instantiation pre-building GA10B QMD templates for one-doorbell batch replay, ordered-replay BSP paths (K3, 8gen3, A210 TORQ, raspi5 V3D), honest `NOT_SUPPORTED` degradation on backends without a graph path; host + sanitizer + 8gen3 board verification, raspi5 graph replay board-verified (`RASPI5_V3D_GRAPH_OK`) | `projects/kuda/libs/kuda/src/graph.c`, `hardwares/nvidia/orin.nano/system/libs/{kuda,ga10b}/` |

### Appendix

| Chapter | Contents |
|------|------|
| [99 Glossary: A Quick Terminology Reference](99-glossary.md) | Every abbreviation and term: full English name, meaning, first-appearance chapter |
| [Q8B Step by Step: Build, SD Card, Boot Test and Expected Results](../../docs/benchmark/q8b-kuda-step-by-step.md) | Manual build inside the platform directory, the MBR SD layout (EFI partition plus ext3 system partition), the boot test with expected serial output, measured three-model numbers, the UEFI DRAM frequency settings, and a troubleshooting chapter | `hardwares/qcom/8gen3/` |
| [MTT E300 Step by Step: Build, Boot Media, Driver Tests and Expected Results](../../docs/benchmark/e300-step-by-step.md) | Building the SMP kernel, userspace and 16 MiB ext3 initramfs bundle; boot media installation for the U-Boot TFTP boot bundle and saved load addresses; serial login and 12-core PSCI expectations; eMMC/NVMe/GEM/I2C/QSPI/GPIO/xHCI/fan test commands and measured throughput; current hardware boundaries and troubleshooting | `hardwares/mthreads/mtt.e300/` |

## Hardware Requirements

- **No hardware needed**: the entire tutorial can be done in the QEMU emulator
  (`porting.qemu`, the recommended starting point)
- For a real-board experience, any supported target works — e.g. a Raspberry Pi
  2B / 3B / 3B+ / Zero 2W / 4B (`hardwares/raspix`), Raspberry Pi 5 (`hardwares/raspi5`),
  or another board listed in the project README's target support matrix
- An SD card of at least 4 GB (for real-board targets)
- A USB-to-TTL serial cable (for watching boot logs on real hardware — highly recommended)

## How to Use This Tutorial

1. **Read in order.** Each chapter assumes you have understood all previous ones.
2. **Do every "follow along".** All code can be compiled and verified directly.
3. **Read against the source.** Every file link points at a real file in this
   repository — open it side by side.
4. When you hit an unfamiliar abbreviation or term, consult the
   **[99 Glossary](99-glossary.md)** first — it collects the full English names
   and one-line explanations of every term; key terms are also annotated where
   they first appear in the text.
5. Don't look up every ARM instruction in the manual; the tutorial explains the
   important ones in place.

## Conventions

- Lines starting with `> ` are commands typed into a terminal
- Comments inside code blocks are part of the tutorial — read them carefully
- The main line is **AArch64 (64-bit ARM)**; 32-bit differences are
  called out separately

Happy learning. By the time you finish every chapter, your understanding of
"how computers actually work" will never be the same.
