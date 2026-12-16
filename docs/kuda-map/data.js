/*
 * kuda / kudacc platform map -- single source of truth.
 * Edit this file to update the cover page; index.html renders everything
 * from here at load time. Counts in the header are derived, not hardcoded.
 */
window.KUDA_MAP = {
  repo: "MisaZhu/ewokos",
  updated: "2026-12",

  header: {
    eyebrow: ["EWOKOS", "KUDA RUNTIME", "KUDACC COMPILER"],
    title: "One CUDA source, five real boards",
    lines: [
      "kuda is the driver-level runtime that already covers five shipped boards.",
      "kudacc is the vendor-independent, retargetable compiler whose four backends land on four of them."
    ],
    legend: { yes: "supported", no: "not applicable / outside this layer" }
  },

  /* supported:false renders the hollow dot + muted style (see A210 kudacc) */
  boards: [
    {
      name: "NVIDIA Jetson Orin Nano",
      tag: "GPU · CUDA",
      specs: ["Tegra234 · GA10B (Ampere)", "8 GB LPDDR5 · 6-core A78AE"],
      image: "images/orin-nano.png",
      kuda:   { supported: true, text: "BSP: GA10B CUDA command channel" },
      kudacc: { supported: true, text: "backend nv -> sm_87 cubin" },
      measured: "~19 tok/s end-to-end Llama decode; bit-identical to the nvcc reference."
    },
    {
      name: "Radxa Dragon Q8B",
      tag: "GPU · MOBILE",
      specs: ["Snapdragon 8cx Gen 3 (SC8280XP)", "Adreno 690 · Hexagon NPU · UEFI"],
      image: "images/q8b.png",
      kuda:   { supported: true, text: "BSP: Adreno 690 batch submit" },
      kudacc: { supported: true, text: "backend qc -> ops.q8b" },
      measured: "Llama-3.2-1B Q4_K_M ~50 tok/s; Qwen3-4B ~15.6 tok/s."
    },
    {
      name: "Raspberry Pi 5",
      tag: "GPU · EMBEDDED",
      specs: ["BCM2712 · 4-core A76 · V3D 7.1", "VideoCore VII · LPDDR4X"],
      image: "images/raspi5.png",
      kuda:   { supported: true, text: "BSP: V3D 7.1 (KVD7, 39 kernels)" },
      kudacc: { supported: true, text: "backend v3d -> ops.v3d" },
      measured: "selftest 504 PASS / 0 FAIL; prefill 23.33, decode 15.5 tok/s."
    },
    {
      name: "SpacemiT K3",
      tag: "NO GPU · RISC-V",
      specs: ["8-core A100 (RV64GCV) · RVV 1.0", "IME2 matrix engine"],
      image: "images/k3.png",
      kuda:   { supported: true, text: "BSP: RVV + IME2" },
      kudacc: { supported: true, text: "backend rv -> .rvk (zero-reloc)" },
      measured: "QEMU-validated built-ins + 57 custom CUDA kernels; runs on-board."
    },
    {
      name: "Zhihe A210",
      tag: "NO GPU · RISC-V",
      specs: ["XuanTie C920 / C908 · RVV 1.0", "TORQ-Tile tensor engine"],
      image: "images/a210.png",
      kuda:   { supported: true, text: "BSP: TORQ-Tile bound ops" },
      kudacc: { supported: false, text: "not one of the four backends" },
      measured: "Quantized ops bound directly; no kudacc artifact involved."
    }
  ],

  pipeline: {
    title: "Build and load path",
    subtitle: "one .cu goes through four backends, lands in one container, is picked by the runtime",
    steps: [
      { name: ".cu source", desc: "one translation unit",              foot: "platform-neutral" },
      { name: "kudacc",     desc: "front-end · mid-end · four backends", foot: "nv / qc / v3d / rv", accent: true },
      { name: "kfatbin",    desc: "sm_87 | ops.q8b | ops.v3d | .rvk",    foot: "four image types, one file" },
      { name: "libkuda",    desc: "selects and loads by arch",           foot: "one API across five boards", accent: true },
      { name: "boards",     desc: "same calls, no recompile",            foot: "source unchanged" }
    ]
  },

  toolset: {
    title: "The toolset on top of it",
    subtitle: "each layer promises a subset and fails honestly — no silent emulation",
    items: [
      { path: "projects/kuda",   name: "libkuda", desc: "CUDA-compatible runtime: context, streams, events, graphs and the five BSPs.",        foot: "the floor everything else stands on" },
      { path: "projects/kudacc", name: "kudacc",  desc: "Retargetable CUDA compiler: one .cu to four images, packed into kfatbin.",            foot: "nv · qc · v3d · rv" },
      { path: "projects/llm",    name: "llm",     desc: "Hand-written GGUF inference; CLI plus llm_server with an OpenAI-compatible API.",     foot: "llama / mistral / qwen2 / qwen3" },
      { path: "projects/PyTorch",name: "PyTorch", desc: "A torch subset: tensors, matmul, norms, nn; device \"kuda\" (\"cuda\" aliases it).",  foot: "q4_k / q6_k weights via KUDA GEMV" },
      { path: "projects/vLLM",   name: "vLLM",    desc: "A serving subset: continuous batching, paged KV, prefix cache, OpenAI HTTP server.",  foot: "built on the torch subset" }
    ]
  },

  progress: {
    title: "IN PROGRESS / NEXT",
    subtitle: "nothing below is claimed as done",
    /* status: starting | in-tree | not-started (drives the chip color) */
    items: [
      {
        name: "NVIDIA DGX Spark", status: "starting", statusLabel: "starting",
        image: "images/dgx-spark.png",
        specs: "GB10 Grace Blackwell · 6144 CUDA cores",
        desc: "BSP bring-up about to start; a kuda target, not yet implemented."
      },
      {
        name: "Jetson Orin NX 16GB", status: "in-tree", statusLabel: "in tree",
        image: "images/orin-nx.png",
        specs: "8x A78AE · HDMI carrier board",
        desc: "Reuses orin.nano's GA10B and kuda libraries unchanged."
      },
      {
        name: "AMD Ryzen AI Max+ 395", status: "not-started", statusLabel: "not started",
        image: "images/ryzen-ai.png",
        specs: "Radeon 8060S · unified memory",
        desc: "No code in tree; the kudacc backend boundary is where an AMD target would enter."
      }
    ],
    footnote: "QEMU RISC-V virt is the pre-silicon check; other BSPs (Orange Pi, Powkiddy, Miyoo, PicoCalc, LEGO EV3, x86) run EwokOS but carry no kuda backend."
  },

  notes: [
    "All five kuda BSPs implement the CUDA Graph callbacks (build / capture / instantiate / launch); there is no NOT_SUPPORTED degradation path.",
    "Not implemented: PTX JIT, arrays / textures, graphics interop, unified memory, IPC; the context is process-wide and not thread-safe."
  ],

  footer: {
    source: "source: github.com/MisaZhu/ewokos — hardwares/*/*/system/libs/kuda · projects/{kuda,kudacc,llm,PyTorch,vLLM}",
    caption: "kuda / kudacc platform map"
  }
};