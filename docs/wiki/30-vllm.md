# 30 vLLM on KUDA: A vLLM-Compatible Serving Subset

> Language: **English** | [中文](30-vllm.zh.md)

**Milestone.** EwokOS now runs a vLLM-compatible inference *and serving*
stack on device: `projects/vLLM` delivers an offline `LLM` engine with
paged KV blocks and continuous batching, plus an OpenAI-compatible HTTP
server, built on the [PyTorch subset](29-pytorch.md) and the
[KUDA compute layer](28-kuda.md). This is the **serving-framework**
consumer of the stack. `projects/llm` proved hand-written quantized decode
on KUDA; `projects/PyTorch` brought a framework-level tensor API; with this
port the *engine* around them — scheduling, paged attention blocks, an
offline batch API and an OpenAI endpoint — runs on EwokOS. It inherits the
torch subset's back-end-agnostic dispatch: verified on the QEMU `virt` CPU
simulator, while on boards the same code loads the KUDA BSP operator
image — the GA10B `ops.cubin` already covers every dispatched kernel, and
Adreno 690's `ops.q8b` covers the LLM-shaped subset with per-op CPU
fallback. The serving stack has since run on real 8gen3 hardware through
the SGLang subset's board verification ([34](34-sglang.md)) with the
portable CPU-sim backend — and on AMD Strix Halo (Radeon 8060S, gfx1151)
with BSP-linked board compute dispatching real GPU kernels through
`TORCH_KUDA_IMAGE`, coexisting with the live GUI over the g2dd CL
transport ([28.6](28-kuda.md)).

## 30.1 What was ported (and what was not)

This is **not** a vendored upstream vLLM: upstream's PagedAttention CUDA
kernels, FastAPI/uvicorn async serving, Ray distributed runtime and dozens
of model architectures do not fit a static microkernel userland. Instead
the port re-implements the *serving surface* of the vLLM API in pure Python
over the torch subset:

| Layer | Artifact | Role |
|---|---|---|
| Offline API | `vllm.LLM`, `SamplingParams`, `RequestOutput` | the familiar `LLM(...).generate/.chat` entrypoint |
| Engine | `vllm/engine` (`llm_engine`, `scheduler`, `block_manager`, `sequence`) | continuous batching, paged KV blocks, copy-on-write fork, prefix caching |
| Model executor | `vllm/model_executor` (`loader`, `layers`, `llama`) | GGUF/HF/npz loading, dense-family forward on torch (llama/gemma/phi3 traits) |
| Serving | `vllm/entrypoints/openai` (`api_server`, `protocol`) | stdlib `ThreadingHTTPServer`, `/v1/models` + `/v1/completions` + `/v1/chat/completions` (SSE) |

Promised surface: `LLM.generate/.chat`, `SamplingParams` (`n`,
`temperature`, `top_p`, `top_k`, `max_tokens`, `stop`, `seed`,
`presence_penalty`, `frequency_penalty`, `repetition_penalty`,
`ignore_eos`), `LLMEngine.add_request/step/abort_request`, paged block
manager with ref-counted physical blocks and CoW fork for parallel
sampling, optional prefix caching, GGUF
(llama/mistral/qwen2/qwen3/gemma/gemma2/phi3) /
HuggingFace safetensors / npz loading, and the OpenAI routes above with
`"stream": true` SSE terminated by `data: [DONE]`.

Deliberate deviations (full table in
[`projects/vLLM/README.md`](../../projects/vLLM/README.md)): dense
families only (llama/mistral/qwen2/qwen3/gemma/gemma2/phi3 traits,
mirroring the projects/llm table; hybrid/MoE archs rejected); reference
attention over paged blocks (KUDA carries the
linear/norm/activation ops, not a fused PagedAttention kernel); fp32
compute with **weights-only** Q4_K/Q6_K blocks; single process / single
thread; continuous batching but no chunked prefill or speculation;
greedy/top-k/top-p sampling but no beam search, logprobs or guided
decoding; stdlib HTTP server but no FastAPI/async engine. Unsupported
fields raise `TypeError`, unsupported architectures raise `ValueError` —
never a silent mis-compute.

## 30.2 How the engine and KUDA fit together

The model forward is a `LlamaModel` built from the torch subset's
`nn`/`functional` surface (RMSNorm, Linear, GQA attention, RoPE,
SiLU/GeGLU MLP).  Gemma's embd·√E scale, (1+w) norms and logit softcaps,
gemma2's post-norms and query_pre_attn_scalar scale, and phi3's fused
projections are trait switches on the same graph (fused tensors are
byte-split at load).  Every covered torch operator dispatches through
KUDA exactly as in
[29.2](29-pytorch.md); the engine adds the *scheduling* around it:

- **Paged KV cache.** Each sequence owns a block table mapping logical
  blocks to ref-counted physical blocks; parallel sampling (`n > 1`)
  forks a sequence with copy-on-write sharing, and prefix caching reuses
  blocks across requests with a common prefix.
- **Continuous batching.** The scheduler mixes prefill and decode in one
  `step()` (FCFS, bounded by `max_num_seqs` / `max_num_batched_tokens`),
  so a new request joins the running batch without waiting for others to
  finish.
- **Quantized weights.** GGUF Q4_K/Q6_K layer projections whose row length
  is a multiple of 256 stay as raw ggml super-blocks; `torch.linear`
  dispatches them to the KUDA `q4k_gemv`/`q6k_gemv` kernels (the same
  blocks `projects/llm` decodes with). Everything else dequantizes to fp32.
  Both GGUF spellings of the attention output projection — llama.cpp's
  standard `attn_output.weight` and the older `attn_o.weight` — map to
  `self_attn.o_proj.weight`.
- **Device-resident loading.** On KUDA devices the loader streams GGUF
  tensors into device-only torch storages
  ([29.2](29-pytorch.md)) in row chunks (`torch._kuda_alloc` +
  `_kuda_upload_at`), so hundreds of MB of weights never pass through the
  process heap; the KV cache and rope tables are allocated directly on
  device (`zeros_device`). On the Strix Halo g2d backend that device
  memory is the kernel's `sys_dma` pool ([28.6](28-kuda.md)), sized by
  `kernel.conf contig_phy_range` — model capacity scales with device
  memory, not with the heap.
- **Serving concurrency.** The HTTP server holds a global lock **per
  engine step**, not per request: HTTP threads parse/serialize
  concurrently, but every `engine.step()` is serialized because the torch
  subset and KUDA contexts are single-threaded. Concurrent requests
  therefore interleave their decode tokens through one batching scheduler.

## 30.3 Building and running

```sh
# from the repository root: PyTorch stages libtorch.a/torch.h, vLLM stages
# the gguf/tok libs + installs the vllm package; each then drives the python
# port's torch-ext/vllm-ext target to link _torch/_vllm as dlopen'd .so's
# into lib-dynload.  Python itself builds the plain interpreter only.
make -C porting.qemu/system ARCH=aarch64 HW=virt projs PyTorch vLLM Python
make -C porting.qemu/system ARCH=aarch64 HW=virt sd

# in the guest
python3 /data/test/vllm/run_all.py        # 67 tests (engine + quantization + archs)
python3 /lib/python3.12/site-packages/vllm/examples/generate.py MODEL --device kuda
python3 -m vllm.entrypoints.openai.api_server --model MODEL --port 8080
```

The OpenAI entrypoint is launched as a **module**, not a `vllm` shell
command: EwokOS execs only ELF images (no `/bin/sh`, no shebang), so
`python3 -m vllm.entrypoints.openai.api_server` is the entrypoint — exactly
how upstream vLLM is launched. From another machine, point an
OpenAI-compatible client at the guest's `http://HOST:8080/v1`.

## 30.4 Verification

- **torch C selftest**: 109 known-value assertions including Q4_K/Q6_K
  dequantize, quantized-linear CPU↔KUDA equivalence and device-only
  storage checks.
- **vLLM host suite**: 82 unittest cases — paged block manager (CoW,
  prefix cache), continuous-batching scheduler, sampler, GGUF/HF/npz
  loaders + tokenizers (including the `attn_output`/`attn_o` GGUF spelling
  regression), Q4_K/Q6_K quantized linear and keep-quantized GGUF
  loading, gemma/gemma2/phi3 arch variants (trait configs, cross-format
  weight identity, softcap/post-norm logits, chat templates), a
  device-resident suite (chunked device upload, device quantized linear,
  `zeros_device` KV/rope, device-to-device CoW block copies, ops on
  device-only operands), and end-to-end generate on cpu and kuda against a
  pure-Python reference forward.
- **OpenAI protocol (host)**: `scripts/test_openai.sh` drives a real
  subprocess server — models, chat/completions non-stream + SSE, greedy
  determinism, stop strings, usage arithmetic, concurrent batching,
  400/404 handling and early-disconnect survival (13 checks).
- **Guest (QEMU virt)**: `/data/test/vllm` 67 OK, `/data/test/pytorch`
  23 OK, `/data/test/python` 119 OK. The OpenAI server is additionally
  verified host→guest over QEMU user-net hostfwd (`/v1/models`, chat
  non-stream, chat/completions SSE).
- **Real GPU board (Strix Halo, gfx1151)**: a real ~800 MB Llama-3.2-1B
  GGUF loads fully device-resident into `sys_dma` memory and greedy decode
  matches the native Linux vLLM reference token-for-token; the python3
  heap stays at 43 MB with the GUI live. The SGLang subset serves this
  same engine over HTTP from the board ([34](34-sglang.md)).

Guest loopback HTTP *clients* are limited by the EwokOS TCP stack (no
`getsockname`, no ephemeral `bind(0)`, non-blocking send returns `EAGAIN`
before connect completes), so in-guest OpenAI verification is done
host→guest; the server binds a concrete host:port through a `server_bind`
that skips the unsupported queries.

## 30.5 Why this milestone matters

- **A serving framework on a microkernel.** `from vllm import LLM` and an
  OpenAI-compatible endpoint now run on an OS with no Linux, no glibc, no
  C++ runtime and no dynamic loader — the engine is pure Python over a
  static C torch core.
- **The full AI stack, composed.** KUDA (compute) → PyTorch (framework) →
  vLLM (serving) are three reusable layers; the same `torch` code that runs
  an MLP demo now backs a batching inference server, and inherits every
  current and future KUDA BSP without source changes.
- **Standard formats, standard API.** GGUF / HuggingFace safetensors / npz
  weights and the OpenAI HTTP contract mean models exported elsewhere and
  clients written for upstream vLLM work against EwokOS unchanged.

---

Next to [29 PyTorch on KUDA](29-pytorch.md) for the framework underneath
and [28 KUDA](28-kuda.md) for the compute layer; the next serving
consumer, [34 SGLang](34-sglang.md), builds its RadixAttention prefix
cache and cache-aware scheduler directly on this subset. Unfamiliar
abbreviations are in the [glossary](99-glossary.md).