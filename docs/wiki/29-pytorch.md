# 29 PyTorch on KUDA: An Inference-First torch Subset

> Language: **English** | [中文](29-pytorch.zh.md)

**Milestone.** EwokOS now runs a PyTorch-compatible tensor/nn API on device:
`projects/PyTorch` delivers an inference-first `torch` subset whose operators
dispatch through [KUDA](28-kuda.md), the CUDA-compatible compute layer, on top
of the [CPython 3.12 port](https://github.com/MisaZhu/ewokos.projects/tree/main/python).
This is the first *framework-level* consumer of KUDA: until now the layer's
operator set served hand-written LLM decode loops (`projects/llm`); with this
port, ordinary `torch` Python code — tensors, `nn.Module`, `state_dict`,
`torch.save`/`torch.load` — runs unchanged on EwokOS. The dispatch is
back-end agnostic: on BSP-less machines (like QEMU `virt`, where the subset
runs on the CPU simulator) it loads the built-in CPU-simulator operator image; on
boards it loads the BSP image via `TORCH_KUDA_IMAGE` — the GA10B
`ops.cubin` already carries every kernel the subset dispatches, and Adreno
690's `ops.q8b` carries the LLM-shaped subset with the documented per-op
CPU fallback for the rest. The torch/vLLM stack has since run on real
8gen3 hardware through the SGLang subset's board verification
([34](34-sglang.md)) with the portable CPU-sim backend — and on AMD
Strix Halo (Radeon 8060S, gfx1151) with a **BSP-linked build dispatching
real GPU kernels** through `TORCH_KUDA_IMAGE`, coexisting with the live
GUI over the g2dd CL transport ([28.6](28-kuda.md)).

## 29.1 What was ported (and what was not)

This is **not** a vendored upstream PyTorch: upstream's autograd engine,
dispatcher, ATen kernel farm and C++ runtime do not fit a static microkernel
userland. Instead the port re-implements the *inference surface* of the torch
API in three thin layers:

| Layer | Artifact | Role |
|---|---|---|
| C core | `libtorch.a` (`libs/torch`) | tensor lifecycle/views, portable CPU ops, KUDA context/module/memory glue, op→kernel dispatch table |
| CPython extension | `_torch` (`module/torchmodule.c`) | dlopen'd `.so` in lib-dynload (built by the python port's `torch-ext` target, driven from PyTorch); tensors, factories, indexing, reductions, activations |
| Python package | `torch/` (`__init__.py`, `nn.py`, `functional.py`, `_io.py`) | the familiar `torch` / `torch.nn` / `torch.nn.functional` surface, `nn.Module` tree, npz save/load |

Promised surface: `tensor/zeros/ones/empty/full/arange`, shape/dtype/device
metadata, slicing and integer indexing, `reshape/view/transpose/t/cat`,
`+ - * /` and comparisons, `sum/mean/max/min/argmax`,
`exp/log/sqrt/abs/neg`, `relu/silu/gelu/tanh/sigmoid/softmax`,
`mm/matvec/linear`, `layer_norm/rms_norm`, `nn.Linear/LayerNorm/RMSNorm/
ReLU/GELU/SiLU/Flatten/Sequential`, `Module.to/cpu/cuda/state_dict/
load_state_dict`, `torch.save/load` (npz), and a `torch.cuda` shim that maps
onto KUDA (`is_available`, `get_device_name`, `.to("kuda")`).

Deliberate deviations (full table in
[`projects/PyTorch/README.md`](../../projects/PyTorch/README.md)):
no autograd (`no_grad` is a passthrough, `is_grad_enabled()` is `False`);
compute dtypes are `float32` and `int64`, plus **weights-only** `q4_k`/`q6_k`
quantized blob dtypes (consumed by `linear`, expanded by `dequantize()`);
save/load is an **npz zip of `.npy`
members, never pickle**; RNG is a deterministic port-friendly generator;
`gelu` is the tanh approximation; uncovered ops fall back to the CPU path
explicitly, never silently mis-compute.

## 29.2 How KUDA carries the ops

Tensors default to host-master: the data lives in process memory and the
device tag selects the execution path. A KUDA-dispatched op on such a tensor
is a synchronous upload → `kuLaunchKernel` → download round trip over the
loaded operator image (the built-in CPU-sim descriptor on BSP-less machines,
the BSP image on boards); `.to(device)` retags and clones.

For model-scale data there is also a **device-only storage** mode: the
storage carries `data=NULL` plus a KUDA device pointer, so the bytes live
only in device memory — on the Strix Halo g2d backend that is the kernel's
`sys_dma` pool, sized by `kernel.conf contig_phy_range`, not the process
heap. The vLLM/SGLang loader uses `torch._kuda_alloc` / `_kuda_upload_at` /
`_kuda_free` / `_kuda_download_rows` and `torch.from_device` to stream GGUF
weights into device memory in chunks, and keeps KV caches and rope tables
device-resident (`zeros_device`). Ops on device-only tensors launch against
the resident buffers without re-uploading the weight bytes; host-facing
paths (`contiguous`, element access) materialize on demand. Model size is
then bounded by device memory, not the process heap.

The dispatch table maps `add/mul` to
`vec_add/vec_mul`, `mm` to `gemm`, `matvec/linear` to `gemv/gemm`, and
`softmax/layer_norm/rms_norm/gelu/silu/argmax` to their fused kernels — the
same operator family that powers LLM decode on Adreno 690
([28.5](28-kuda.md)). Weights-only `q4_k`/`q6_k` tensors (raw ggml
super-blocks wrapped via `torch.frombuffer(raw, dtype=torch.q4_k)`) are
opaque to elementwise ops: `linear` dispatches them to the
`q4k_gemv`/`q6k_gemv` kernels, and `t.dequantize()` expands them to fp32 —
the same blocks `projects/llm` decodes with, now behind the torch API.

One link-contract subtlety: `libkuda.a` alone carries only a **weak empty**
sim-module descriptor; the strong 68-kernel table lives in the ops C twins.
On machines without a BSP (like `virt`), `libtorch.a` therefore compiles those
twins itself (`-x c -DKUDA_SIM`) so the strong descriptor wins at link time —
the same contract `projects/llm` uses with its BSP libraries.

## 29.3 Building and running

```sh
# from the repository root: stages libtorch.a/torch.h, installs the torch
# package, then drives the python port's torch-ext target to link _torch as
# a dlopen'd .so into lib-dynload.  Python itself builds unchanged.
make -C porting.qemu/system ARCH=aarch64 HW=virt projs PyTorch Python
make -C porting.qemu/system ARCH=aarch64 HW=virt sd

# in the guest
python3 /data/test/pytorch/run_all.py                          # 23 tests
python3 /lib/python3.12/site-packages/torch/examples/mlp.py    # fixed-weight MLP
```

`examples/mlp.py` builds a `LayerNorm → Linear → ReLU → Linear` network with
fixed weights, loads it through `state_dict`, and compares cpu and kuda
outputs against a hand-computed pure-Python reference (tolerance 1e-4).

## 29.4 Verification

- **C selftest**: 109 known-value assertions including CPU↔KUDA equivalence,
  Q4_K/Q6_K dequantize + quantized-linear checks and device-only storage
  (alloc/upload/download/free) checks
  (`tests/test_torch.c`, host runner `scripts/run_host_selftest.sh`).
- **Python suite**: `data/test/pytorch/test_torch.py`, 23 unittest cases
  (factories, indexing, reductions, nn round-trips, npz I/O, cpu↔kuda
  equivalence) — green on the host shim and on the QEMU `virt` guest.
- **Demo**: the MLP example passes on both `cpu` and `kuda` devices.
- **Real board (8gen3, Adreno 690)**: the 23-case guest suite
  (`/data/test/pytorch/run_all.py`) passed in-process on a board running
  the torch/vLLM stack with the portable CPU-sim backend (cpu↔kuda
  equivalence included); re-verified on 2026-12-26 together with the
  SGLang suite after the vfs/vfsd/sdfsd/shell fixes ([34](34-sglang.md)).
- **Real GPU board (Strix Halo, gfx1151)**: with
  `TORCH_KUDA_IMAGE=/lib/kuda/ops.gfx1151`, `matmul` dispatches to the
  Radeon 8060S through g2dd's CL transport and returns exact results
  (ones(256)² = 256; arange(4)² matches a pure-Python reference); small
  elementwise ops take the documented CPU fallback. The SGLang 39-case
  suite passes on the same path in 0.94 s with the GUI live
  ([34](34-sglang.md)).
- **Device-resident 1B model (same board)**: the vLLM/SGLang subsets load a
  real ~800 MB GGUF (Llama-3.2-1B) entirely into `sys_dma` device memory via
  device-only storages — weights, KV cache and rope tables never touch the
  process heap. Greedy decode matches the native reference while the
  python3 heap stays at 43 MB and the GUI stays alive
  ([30](30-vllm.md), [34](34-sglang.md)).

The guest suite lives in its own directory (`/data/test/pytorch`) so the
CPython port suite (`/data/test/python`, 119 tests) stays independent.

## 29.5 Why this milestone matters

- **Framework API on a microkernel.** `import torch` now works on an OS with
  no Linux, no glibc, no C++ runtime and no dynamic loader — the whole stack
  is static C plus a pure-Python package.
- **One source, many back ends.** The same torch code runs on the KUDA CPU
  simulator on any machine and inherits every current and future KUDA BSP
  (Adreno 690 GLSL images, GA10B cubins, TORQ-Tile RVV) without source changes.
- **A path for real models.** npz `state_dict` interchange plus the nn module
  tree means weights trained elsewhere can be exported and run on device;
  the operator set is the same one already proven by on-device LLM decode.

---

Next to [28 KUDA: a CUDA-Compatible Compute Layer](28-kuda.md) for the layer
underneath and [30 vLLM on KUDA](30-vllm.md) for the serving engine built on
top; unfamiliar abbreviations are in the [glossary](99-glossary.md).