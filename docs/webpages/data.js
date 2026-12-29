/*
 * kuda / kudacc platform map -- single source of truth.
 * Edit this file to update the cover page; index.html renders everything
 * from here at load time. Counts in the header are derived, not hardcoded.
 */
window.KUDA_MAP = {
  repo: "MisaZhu/ewokos",
  updated: "2026-12",

  /* Top navigation uses hash routes. Articles are listed under updates.items;
     the cover (#/home) is reached by clicking the EWOKOS brand, not a tab */
  nav: [
    { id: "screenshots", label: "Screenshots" },
    { id: "hardware", label: "Real Hardware" },
    { id: "kuda", label: "KUDA Platform Map" },
    { id: "updates", label: "Updates" },
    { id: "related", label: "Related Projects" }
  ],

  home: {
    eyebrow: "EWOKOS · MICROKERNEL OS",
    title: "A microkernel OS, from boot log to GPU compute",
    lines: [
      "Written from scratch: kernel, user-space services, native libc and an X-like desktop.",
      "Explore the running system, real hardware, the CUDA-compatible platform, related projects and the latest updates."
    ],
    entries: [
      {
        view: "screenshots",
        kicker: "ENTRY 01 · THE RUNNING SYSTEM",
        name: "EwokOS Screenshots",
        desc: "Boot to desktop on QEMU virt: kernel console, themed compositor and dock, app launcher, live system dashboards — every driver a user-space process.",
        image: "images/shots/desktop.jpg",
        foot: "6 shots · kernel / GUI / system tools"
      },
      {
        view: "kuda",
        kicker: "ENTRY 02 · GPU COMPUTE",
        name: "KUDA / kudacc Platform Map",
        desc: "One CUDA source, six real boards: the driver-level runtime, the retargetable compiler with five backends, the build/load path and the toolset on top.",
        image: "images/raspi5.png",
        foot: "6 BSPs · 5 backends · measured on board"
      },
      {
        view: "hardware",
        kicker: "ENTRY 03 · ON THE BOARDS",
        name: "Real Hardware Gallery",
        desc: "Photos from the devices themselves: handhelds, a robot, bar-type DSI panels and Snapdragon 2-in-1 laptops booting and running the same desktop — no emulator in sight.",
        image: "images/hardware/handheld-trio-desktop.jpg",
        pad: true,
        foot: "8 photos · handhelds / robot / bar panels / 8gen3 2-in-1s"
      },
      {
        view: "related",
        kicker: "ENTRY 04 · AROUND EWOKOS",
        name: "Third-party & Related Projects",
        desc: "Open-source projects built on or around EwokOS, each in its own repository: framework ports, ready-to-boot images and more — what they are and where to find them.",
        image: "images/related/ewokos-desktop-ui.png",
        foot: "4 projects · Qt port / VM images / desktop / Wayland"
      },
      {
        view: "updates",
        kicker: "ENTRY 05 · PROJECT NEWS",
        name: "Updates",
        desc: "Follow EwokOS development through engineering notes, hardware reports and benchmarks.",
        image: "images/shots/desktop.jpg",
        foot: "EwokOS project updates"
      }
    ]
  },

  updates: {
    eyebrow: "EWOKOS · PROJECT NEWS",
    title: "Updates",
    lines: ["Engineering notes, hardware reports and benchmarks from the EwokOS project."],
    /* Prepend new articles here. Keep id stable for #/id links.
       Dates use YYYY-MM or YYYY-MM-DD. The preview image is optional. */
    items: [
      {
        id: "kuda-amd",
        href: "kuda-amd.html",
        date: "2026-12",
        name: "KUDA on AMD",
        title: "No ROCm. No Linux. The entire CUDA-compatible edge inference chain on an AMD chip.",
        summary: "Kudacc and KUDA run Llama-3.2-1B on the Radeon 8060S at 247.29 tokens per second after warm-up.",
        image: "images/kuda-amd-layers.svg"
      }
    ]
  },

  screenshots: {
    eyebrow: "EWOKOS · SCREENSHOTS",
    title: "The system, running",
    lines: [
      "QEMU virt (aarch64, 4 cores, 8 GB): from the first kernel print to a themed desktop.",
      "Click any shot to enlarge."
    ],
    items: [
      { image: "images/shots/boot.jpg",    tag: "KERNEL · VIRT",   name: "Boot console",      desc: "Kernel bring-up: memory map, SMP start of cores 0-3, and the login prompt on /dev/tty0." },
      { image: "images/shots/desktop.jpg", tag: "GUI · XSERVERD",  name: "Desktop & dock",    desc: "The xserverd compositor with a themed wallpaper, status bar and the application dock." },
      { image: "images/shots/xapps.jpg",   tag: "APPS · XAPPS",    name: "App launcher",      desc: "Native apps and folders: calendar, calculator, SndPlayer, xread, ereader, macemu, nesemu, Vulkan/OpenGL demos and more." },
      { image: "images/shots/sysinfo.jpg", tag: "SYSTEM · SYSINFO", name: "sysinfo dashboard", desc: "Live memory and per-core CPU usage with the physical memory map, refreshing every second in xconsole." },
      { image: "images/shots/xprocs.jpg",  tag: "SYSTEM · XPROCS", name: "Process monitor",   desc: "xprocs lists every service: drivers, daemons and apps are ordinary user-space processes with per-process CPU and heap." },
      { image: "images/shots/widgets.jpg", tag: "GUI · WIDGETS",   name: "Desktop widgets",   desc: "xcores CPU/memory graphs and an analog clock beside a shell running ps -af — 55 tasks, ~3% memory used." },
      { image: "images/shots/theme-opencde.jpg", tag: "THEME · OPENCDE", name: "OpenCDE (SGI 4Dwm) theme", desc: "Motif/4Dwm-style decoration: the Setup appearance pane behind an xconsole running ps -af over a patterned wallpaper." },
      { image: "images/shots/theme-macosx.jpg", tag: "THEME · MACOSX", name: "macOS-style theme + Vulkan teapot", desc: "The macosx theme with traffic-light buttons: Setup appearance, the vkteapot Vulkan demo and xcores per-core CPU graphs." },
      { image: "images/shots/cards-finder.jpg", tag: "APPS · GAMES & FILES", name: "Cards & finder", desc: "Klondike solitaire (Cards), the xfinder file manager and xcores CPU/memory graphs sharing one desktop." },
      { image: "images/shots/theme-misa-glass.jpg", tag: "THEME · MISA GLASS", name: "Misa liquid-glass desktop", desc: "Liquid-glass frost: the widget++ calendar dashboard, calculator and Setup Wi-Fi pane over a themed wallpaper." }
    ]
  },

  hardware: {
    eyebrow: "EWOKOS · REAL HARDWARE",
    title: "Real hardware, real panels",
    lines: [
      "Photos from the boards themselves: handhelds, a robot, bar-type DSI panels and Snapdragon 8cx Gen 3 2-in-1s, all running the same system.",
      "Click any photo to enlarge."
    ],
    items: [
      { image: "images/hardware/miyoo-mini-boot.jpg",      tag: "HANDHELD · MIYOO",      name: "Miyoo Mini boot console",   desc: "Board boot log: the 128 MB memory map, allocatable pages, SMP core start and the first user-space processes on the Miyoo Mini." },
      { image: "images/hardware/uconsole-matrix-clock.jpg", tag: "CLOCKWORK · UCONSOLE", name: "uConsole matrix clock",     desc: "The Clockwork uConsole DSI panel under the raspix overlay: matrix-rain clock on real hardware, with panel, power and PWM audio from the same overlay." },
      { image: "images/hardware/handheld-trio-desktop.jpg", tag: "GUI · XSERVERD",       name: "Three handhelds, one desktop", desc: "The same themed compositor, app launcher and widget test on three handheld form factors — the desktop image stays panel- and board-agnostic." },
      { image: "images/hardware/xgo-robot-desktop.jpg",     tag: "ROBOT · XGO.PI",       name: "XGO robot panel",           desc: "The raspix xgo.pi overlay drives the robot's 320×240 front panel: EwokOS menu and dock on wheels, with camera and motion apps in the same rootfs." },
      { image: "images/hardware/raspi5-bar-macemu.jpg",     tag: "RASPI5 · DSI BAR",     name: "Bar panel on Pi 5",         desc: "A bar-type DSI LCD on Raspberry Pi 5: themed desktop and the xconsole process list beside a classic Mac session running in macemu." },
      { image: "images/hardware/raspix-bar-mac1984.jpg",    tag: "RASPIX · MAC1984",     name: "Mac1984 on the bar panel",  desc: "raspix on a bar-type panel with the xwm_mac1984 theme: xconsole, finder and the xim_vkey soft keyboard; a mini handheld beside it runs the same desktop." },
      { image: "images/hardware/robokala-tw220-desktop.jpg", tag: "2-IN-1 · 8GEN3",      name: "Robo & Kala TW220 desktop", desc: "The Robo & Kala TW220 2-in-1 (Snapdragon 8cx Gen 3 / SC8280XP) running the full desktop on its 2560×1600 DSI panel: app launcher, status bar and dock, with Goodix Berlin touch and the TW220 power daemon in the same rootfs." },
      { image: "images/hardware/matebook-ego-wallpaper.jpg", tag: "2-IN-1 · 8GEN3",      name: "MateBook E Go first light", desc: "Huawei MateBook E Go (gaokun3, SC8280XP): themed wallpaper and dock on the CSOT 2560×1600 panel — shown here on its native portrait 1600×2560 scan-out, so the landscape desktop lands sideways." }
    ]
  },

  /* third-party & related projects: add an item here to list a new one.
     pad:true letterboxes a logo-style image instead of cropping it. */
  related: {
    eyebrow: "EWOKOS · RELATED PROJECTS",
    title: "Third-party & related projects",
    lines: [
      "Open-source projects built on or around EwokOS, each living in its own repository.",
      "Click a card to open the project."
    ],
    items: [
      {
        name: "ewokos.qt",
        url: "https://github.com/MisaZhu/ewokos.qt",
        image: "images/related/ewokos-qt.png",
        pad: true,
        tag: "FRAMEWORK PORT · QT 5.15",
        by: "MisaZhu · EwokOS author",
        desc: "The Qt framework ported to EwokOS: a vendored qtbase 5.15 cross-built as static libraries, plus a native \"ewokos\" QPA platform plugin so Qt Widgets applications run as EwokOS programs.",
        points: [
          "QPA plugin: window, backing store, screen, event dispatcher, font database and key map",
          "ewokos-g++ mkspec and an SDK install of headers, static libraries and the moc / uic / rcc host tools",
          "demo/ plus an apps/ tree: qterminal, pcmanfm-qt, notepadqq, nomacs, simulide and more"
        ],
        foot: "Apache-2.0 · C++ / Qt Widgets"
      },
      {
        name: "ewokos-vm-images",
        url: "https://github.com/7487/ewokos-vm-images",
        image: "images/related/ewokos-vm-images.png",
        tag: "COMMUNITY · VM IMAGES",
        by: "7487 · community-maintained",
        desc: "Ready-to-boot EwokOS virtual machine images for QEMU and cloud labs — try the microkernel, the serial shell and the graphical desktop without building anything. Kernel, drivers and apps come from MisaZhu/ewokos.",
        points: [
          "ARM64 desktop: kernel + 1 GiB QCOW2 root disk, boots straight to a 1280×720 desktop",
          "ARM64 console: kernel + 128 MiB QCOW2 root disk, serial login for kernel study and headless CI",
          "x86-64 PC: 193 MiB VDI whole-disk image, BIOS or UEFI boot",
          "Launchers for macOS and Ubuntu, GitHub Codespaces / Actions, and cloud entry points (AWS EC2, Alibaba Cloud ECS, Azure VM, OpenStack Glance)"
        ],
        foot: "release ZIPs with SHA-256 checksums"
      },
      {
        name: "ewokos-desktop",
        url: "https://github.com/purefactory/ewokos-desktop",
        image: "images/related/ewokos-desktop.png",
        tag: "COMMUNITY · DESKTOP ENVIRONMENT",
        by: "purefactory · community-maintained",
        desc: "A native AArch64 desktop environment built around Desk Protocol v1.0: a damage-tracked C compositor (deskd), a multi-stream audio mixer (audiod), a zero-copy X compatibility bridge (xdeskd) and a resident multi-app TSX runtime (/bin/nsh). Overlays onto an existing EwokOS rootfs — no kernel or SDK source changes.",
        points: [
          "deskd: damage-tracked surfaces, double-buffered zero-copy swapchains, Subsurface media / 3D engines and /dev/g2d acceleration",
          "Seven pure-TSX apps share one resident /bin/nsh binary: desktop shell, Finder, Music, Video, Studio 3D and System Settings",
          "Live system-wide theme hot-reload: window chrome, MenuBar, Dock and every open application update on theme switch",
          "xdeskd exposes desk surfaces as X shared memory, so unmodified EwokOS X applications run natively on deskd"
        ],
        foot: "C11 / Rust / TSX · builds against a read-only EwokOS SDK"
      },
      {
        name: "Ewok Wayland Desktop",
        url: "https://github.com/itmuse/EwokOS/tree/feature/wayland",
        image: "images/related/ewokos-wayland.jpg",
        tag: "COMMUNITY · NATIVE WAYLAND",
        by: "itmuse · community-maintained",
        desc: "A native Wayland desktop on the feature/wayland branch of the EwokOS tree: a real Wayland compositor (ewwayd), the ewwl client library and a complete shell with launcher, workspaces, dock, control centre, settings and daily apps. Runs without an X server or Linux userspace, on the unmodified EwokOS kernel.",
        points: [
          "ewwayd speaks the standard Wayland wire protocol (wl_compositor, wl_shm, xdg_wm_base, wl_seat, ...) plus EwokOS desktop extensions — exercised by an upstream libwayland-client 1.23.1 conformance probe",
          "CPU software composition with damage tracking, snapshot reuse and per-output 100% / 150% / 200% scaling; drives displayd directly, no xserverd or /dev/x",
          "Full shell: dynamic workspaces with floating / tiled / scrolling layouts, overview, notifications, themes, lock screen, Pinyin IME and touch gestures",
          "NSH/TSX apps run alongside native apps through wlnsh; boots straight into a Wayland session on QEMU AArch64"
        ],
        foot: "C · kernel unmodified · full guide in docs/wayland"
      }
    ],
    note: "Third-party projects are maintained by their own authors in their own repositories; check each project for its license, status and support."
  },

  header: {
    eyebrow: ["EWOKOS", "KUDA RUNTIME", "KUDACC COMPILER"],
    title: "One CUDA source, seven real boards",
    lines: [
      "kuda is the driver-level runtime that already covers seven boards.",
      "kudacc is the vendor-independent, retargetable compiler whose six backends cover all seven of them — the M4 compute path is now device-verified on the real AGX GPU."
    ],
    legend: { yes: "supported", no: "not applicable / outside this layer" }
  },

  /* distinct kudacc backends (the two Orins share nv) - drives the stat chip */
  backends: ["nv", "qc", "v3d", "rv", "amdgpu", "m4"],

  /* supported:false renders the hollow dot + muted style */
  boards: [
    {
      name: "NVIDIA Jetson Orin Nano",
      tag: "GPU · CUDA",
      specs: ["Tegra234 · GA10B (Ampere)", "8 GB LPDDR5 · 6-core A78AE"],
      image: "images/orin-nano.png",
      kuda:   { supported: true, text: "BSP: GA10B CUDA command channel" },
      kudacc: { supported: true, text: "backend nv -> sm_87 cubin" },
      measured: "kllm: Llama-3.2-1B 98.6 tok/s, Qwen3-4B 33.2, Gemma-4-E4B 27.3 (77-81% of the 102.4 GB/s HBM roofline). kudacc 88-kernel image 96.5 / 29.7 / 21.5 vs nvcc 99.1 / 29.5 / 21.5."
    },
    {
      name: "NVIDIA Jetson Orin NX",
      tag: "GPU · CUDA",
      specs: ["Tegra234 · GA10B (Ampere)", "16 GB · 8-core A78AE · HDMI"],
      image: "images/orin-nx.png",
      kuda:   { supported: true, text: "BSP: GA10B, shared with Orin Nano" },
      kudacc: { supported: true, text: "backend nv -> sm_87 cubin" },
      measured: "On-board bring-up complete; runs orin.nano's GA10B and kuda libraries unchanged."
    },
    {
      name: "Radxa Dragon Q8B",
      tag: "GPU · MOBILE",
      specs: ["Snapdragon 8cx Gen 3 (SC8280XP)", "Adreno 690 · Hexagon NPU · UEFI"],
      image: "images/q8b.png",
      kuda:   { supported: true, text: "BSP: Adreno 690 batch submit" },
      kudacc: { supported: true, text: "backend qc -> ops.q8b" },
      measured: "Llama-3.2-1B Q4_K_M 54.7 tok/s, Qwen3-4B 17.1, Gemma-4-E4B 14.1 (prose); prompt-lookup spec k3 lifts repeat to 87.3 / 27.0 / 24.1; vec_add 55.9 GB/s, selftest 478/0."
    },
    {
      name: "Raspberry Pi 5",
      tag: "GPU · EMBEDDED",
      specs: ["BCM2712 · 4-core A76 · V3D 7.1", "VideoCore VII · LPDDR4X"],
      image: "images/raspi5.png",
      kuda:   { supported: true, text: "BSP: V3D 7.1 (KVD7, 55 kernels)" },
      kudacc: { supported: true, text: "backend v3d -> ops.v3d" },
      measured: "55-kernel ops.v3d + device argmax, MTP drafting on: small synthetic model decode 23.4 tok/s, prefill 39.1; selftest 432/0 (qwen35) + 700/0 (llama/gemma4/qwen3); vec_add ~11.1 GB/s."
    },
    {
      name: "SpacemiT K3",
      tag: "NO GPU · RISC-V",
      specs: ["8-core A100 (RV64GCV) · RVV 1.0", "IME2 matrix engine"],
      image: "images/k3.png",
      kuda:   { supported: true, text: "BSP: RVV + IME2" },
      kudacc: { supported: true, text: "backend rv -> .rvk (zero-reloc)" },
      measured: "Qwen3-0.6B Q4_0 pp128/tg64 703.7 / 55.8 tok/s; Qwen3.5-2B 378.8 / 19.2; k3_rvk_check all PASS on board."
    },
    {
      name: "AMD Strix Halo",
      tag: "GPU · X86-64",
      specs: ["Ryzen AI Max+ 395 · Radeon 8060S (gfx1151)", "40 CU · LPDDR5X unified memory · UEFI / BIOS"],
      image: "images/ryzen-ai.png",
      kuda:   { supported: true, text: "BSP: gfx1151 compute channel" },
      kudacc: { supported: true, text: "backend amdgpu -> ops.gfx1151" },
      measured: "kllm Llama-3.2-1B Q4_K_M: 247.3 tok/s warmed decode (4.08 ms/token; 1.12× AMD's 220, 1.010× llama.cpp Vulkan 244.8), prefill ~4.0k tok/s, copy ceiling 196.4 GB/s; kuda_op_check all PASS. SGLang serves a device-resident 1B GGUF over HTTP with the GUI live (sys_dma, 43 MB python heap).",
      article: "kuda-amd"
    },
    {
      name: "Apple Mac mini (M4)",
      tag: "GPU · APPLE",
      specs: ["Apple M4 (Mac16,10) · 10-core 4P+6E", "AGX Apple9 · 10-core GPU · 16 GiB"],
      image: "images/macmini-m4.png",
      kuda:   { supported: true, text: "BSP: AGX dynamic shader registration on the g2dd transport" },
      kudacc: { supported: true, text: "backend m4 -> ops.m4 (KAGX, 57 kernels)" },
      measured: "Board port verified (UEFI -> ANS2 NVMe ext3 rootfs, 10-core SMP, 5120x2160@60 HiDPI desktop, AGX 2D/3D, BCM4388 Wi-Fi/BT, DWC3 USB host, audio, H.264/HEVC/VP9 decode). The kuda/kudacc compute path is device-verified on the real AGX GPU: the full kuda_vec_add suite PASS (66 functional checks — vec_add, eltwise, rope, gelu, q4_k/q6_k/q5_k GEMV, scale_f32, q8_0/q4_0, silu_mul, rope_qk), including a run after the llm bench in the same g2dd lifetime on the 2 MiB code-region build (24 unique kernels registered, clean slog), with content-hash shader dedup in g2dd across runs. LLM decode measured on the real AGX GPU (llm --bench, synthetic llama E=1024 L=4 KV=4 HD=64 FF=4096 V=4096 CTX=256, ops.m4) after client-side deferred launch batching (up to 195 launches per AGX firmware submit) and the AGX binding-3 params-page collision fix: pp16 85.4-86.8 tok/s, tg126 29.7-30.2 tok/s across repeat runs (vs 29.8/16.5 with per-launch sync), L=1 tiny model pp8 ~200-210 tok/s, tg7 ~151-171 tok/s, greedy token ids deterministic across reboot, short-context decode 68.6-68.8 tok/s at 48.2 launches/token. AGX dynamic code region enlarged 1->2 MiB (57-kernel ops.m4 set ~806 KiB) and entry blocks [0x340,0x7f80) reserved from dynamic main/launch allocation so vk_g3d + llm + suite kernels coexist (previously 701 at dyn=18). Earlier per-launch-sync measurements: vec_add n=1M up to 21.5 GB/s, q4k_gemv N=14336 K=4096 2.48 ms (13.3 GB/s weights), memcpy 4MB HtoD up to 27.8 GB/s; under batching, event-timed per-launch perf in the suite reads 0.000 ms (all work completes at flush). Real 1B-model decode pending a donor board (Strix Halo measures 247.3 tok/s on Llama-3.2-1B Q4_K_M). Remaining on the port: ANE, multi-display / DP MST, physical hotplug checks."
    }
  ],

  pipeline: {
    title: "Build and load path",
    subtitle: "one .cu goes through six backends, lands in one container, is picked by the runtime",
    steps: [
      { name: ".cu source", desc: "one translation unit",              foot: "platform-neutral" },
      { name: "kudacc",     desc: "front-end · mid-end · six backends", foot: "nv / qc / v3d / rv / amdgpu / m4", accent: true },
      { name: "kfatbin",    desc: "sm_87 | ops.q8b | ops.v3d | .rvk | ops.gfx1151 | ops.m4", foot: "six image types, one file" },
      { name: "libkuda",    desc: "selects and loads by arch",           foot: "one API across seven boards", accent: true },
      { name: "boards",     desc: "same calls, no recompile",            foot: "source unchanged" }
    ]
  },

  toolset: {
    title: "The toolset on top of it",
    subtitle: "each layer promises a subset and fails honestly — no silent emulation",
    items: [
      { path: "projects/kuda",   name: "libkuda", desc: "CUDA-compatible runtime: context, streams, events, graphs and the seven BSPs.",     foot: "the floor everything else stands on" },
      { path: "projects/kudacc", name: "kudacc",  desc: "Retargetable CUDA compiler: one .cu to six images, packed into kfatbin.",            foot: "nv · qc · v3d · rv · amdgpu · m4" },
      { path: "projects/llm",    name: "llm",     desc: "Hand-written GGUF inference; CLI plus llm_server with an OpenAI-compatible API.",     foot: "10 arch traits: llama / qwen / gemma / phi3 families" },
      { path: "projects/PyTorch",name: "PyTorch", desc: "A torch subset: tensors, matmul, norms, nn; device \"kuda\" (\"cuda\" aliases it).",  foot: "q4_k / q6_k weights via KUDA GEMV · device-only storages for device-resident models" },
      { path: "projects/vLLM",   name: "vLLM",    desc: "A serving subset: continuous batching, paged KV, prefix cache, OpenAI HTTP server.",  foot: "7 dense archs (llama → gemma2 / phi3) on the torch subset" },
      { path: "projects/SGLang", name: "SGLang",  desc: "RadixAttention serving: page-granular radix KV cache, cache-aware LPM scheduler, native /generate + OpenAI routes.", foot: "pure Python importing vLLM — no C module of its own" }
    ]
  },

  progress: {
    title: "IN PROGRESS / NEXT",
    subtitle: "nothing below is claimed as done",
    /* status: starting | in-tree | not-started (drives the chip color) */
    items: [
      {
        name: "Zhihe A210", status: "in-tree", statusLabel: "in-tree",
        image: "images/a210.png",
        specs: "XuanTie C920 / C908 · RVV 1.0 · TORQ-Tile tensor engine",
        desc: "kuda BSP in tree (TORQ-Tile bound ops, RVV kernels); board port at boot-probe stage, no kudacc backend yet."
      },
      {
        name: "NVIDIA DGX Spark", status: "starting", statusLabel: "starting",
        image: "images/dgx-spark.png",
        specs: "GB10 Grace Blackwell · 6144 CUDA cores",
        desc: "BSP bring-up about to start; a kuda target, not yet implemented."
      },
      {
        name: "Sony PlayStation 5 Slim", status: "starting", statusLabel: "starting",
        image: "images/ps5-slim.png",
        specs: "AMD Oberon Plus APU (6 nm) · 8× Zen 2 · RDNA 2 36 CU · 16 GB GDDR6",
        desc: "EwokOS port about to start: signed/encrypted boot chain with no UEFI/ACPI handoff, custom 1 TB SSD plus M.2 NVMe; nothing implemented yet."
      },
      {
        name: "MThreads MTT E300", status: "in-tree", statusLabel: "in-tree",
        image: "images/mtt-e300.png",
        specs: "M1000 Changjiang SoC · 12× Cortex-A78 · MUSA GPU + dual NPU",
        desc: "EwokOS board port in tree: 64GB RAM, 12-core PSCI SMP, serial login; eMMC/NVMe reads, GEM Ethernet (~645 Mbps RX / ~315 Mbps TX), I2C/PCA9555, QSPI, GPIO, PCIe xHCI and fan verified on board. GPU/DPU blocked on closed vendor firmware; NPU not started."
      }
    ],
    footnote: "QEMU RISC-V virt is the pre-silicon check; other BSPs (Orange Pi, Powkiddy, Miyoo, PicoCalc, LEGO EV3, generic x86) run EwokOS but carry no kuda backend."
  },

  notes: [
    "All seven kuda BSPs implement the CUDA Graph callbacks (build / capture / instantiate / launch); there is no NOT_SUPPORTED degradation path.",
    "Not implemented: PTX JIT, arrays / textures, graphics interop, unified memory, IPC; the context is process-wide and not thread-safe."
  ],

  footer: {
    source: "source: github.com/MisaZhu/ewokos — hardwares/*/*/system/libs/kuda · projects/{kuda,kudacc,llm,PyTorch,vLLM,SGLang}",
    caption: "kuda / kudacc platform map"
  }
};
