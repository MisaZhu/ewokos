# 34 SGLang on the vLLM Subset: RadixAttention Serving on EwokOS

> Language: **English** | [中文](34-sglang.zh.md)

**Milestone.** EwokOS now runs a second serving framework:
`projects/SGLang` delivers an SGLang-compatible inference and serving
layer — the **RadixAttention** radix-tree KV prefix cache, a
**cache-aware LPM scheduler** with retract preemption, the
`sglang.Engine` offline API and `python3 -m sglang.launch_server` —
built directly on the [vLLM subset](30-vllm.md), which sits on the
[PyTorch subset](29-pytorch.md) and the [KUDA compute layer](28-kuda.md).
Where chapter 30 proved continuous batching over paged KV blocks, this
port adds the features that define SGLang upstream: prefix reuse across
requests *and turns* through a shared radix tree, and scheduling that
exploits it. The port is **pure Python with no C module of its own**:
the model forward, GGUF/HF/npz loaders, tokenizers, sampler and sequence
state are imported from the `vllm` package (dependency direction follows
ownership: SGLang → vLLM → PyTorch → Python). Verified on the QEMU
`virt` aarch64 guest and on real 8gen3 hardware (Snapdragon 8 Gen 3,
Adreno 690) — unit suite and host→guest/board HTTP both green — and on
AMD Strix Halo (Radeon 8060S, gfx1151) with the **real GPU**: a
BSP-linked `_torch.so` dispatches through `TORCH_KUDA_IMAGE` over g2dd's
CL transport while the GUI keeps rendering — including a device-resident
1B GGUF served end-to-end over HTTP. The 8gen3 board build links
the same portable KUDA CPU-sim backend as QEMU, so that verification
covers the serving surface on real hardware; the Adreno BSP operator
image remains the compute path of the native `llm`/kudacc stack there.

## 34.1 What was ported (and what was not)

This is **not** a vendored upstream SGLang: upstream's GPU radix
kernels, multi-process TokenizerManager/Scheduler/DetokenizerManager ZMQ
pipeline, frontend language (`sgl.gen`/`select`/`fork`), speculative
decoding and TP/DP/EP distribution do not fit a static microkernel
userland. Instead the port re-implements SGLang's *serving surface* in
pure Python over the vLLM subset:

| Layer | Artifact | Role |
|---|---|---|
| Offline API | `sglang.Engine`, dict `sampling_params` | `Engine(...).generate/.chat`, upstream-shaped results with `meta_info.cached_tokens` |
| RadixAttention | `sglang/srt/mem_cache/radix_cache.py` | page-granular radix tree over token ids + page pool, lock refs, LRU eviction, insert dedup |
| Scheduler | `sglang/srt/managers/scheduler.py` | cache-aware LPM/FCFS admission, chunked prefill, running cap, retract preemption |
| Serving | `sglang/srt/entrypoints/http_server.py`, `sglang.launch_server` | stdlib `ThreadingHTTPServer`; native `/generate` + OpenAI routes, SSE |

Promised surface: `Engine.generate(prompt=...)/.generate(input_ids=...)`,
`.chat`, `.flush_cache`, `.get_server_info`; results are
`{"text", "output_ids", "meta_info": {id, finish_reason, prompt_tokens,
completion_tokens, cached_tokens}}` where `cached_tokens` reports how
many prompt tokens the radix cache skipped. `sampling_params` is a dict
(`max_new_tokens`, `temperature`, `top_p`, `top_k` with -1 = all, `stop`,
`ignore_eos`, `presence_penalty`, `frequency_penalty`,
`repetition_penalty`, `seed`). The server keeps upstream's module form
and default port: `python3 -m sglang.launch_server --model-path PATH
[--host H] [--port 30000] [--page-size N] [--schedule-policy lpm|fcfs]
[--disable-radix-cache] ...`, with native routes `GET /health`,
`GET /get_model_info`, `GET /get_server_info`, `POST /generate`
(cumulative SSE when `"stream": true`), `POST /flush_cache`, plus the
OpenAI routes `/v1/models`, `/v1/completions`, `/v1/chat/completions`
(delta SSE) — wire shaping reuses the vLLM subset's protocol helpers.

Deliberate deviations (full table in
[`projects/SGLang/README.md`](../../projects/SGLang/README.md)):
dense-family models only — llama/mistral/qwen2/qwen3/gemma/gemma2/phi3
(inherited from the vLLM subset; hybrid/MoE archs rejected); the radix
tree is **page-granular** (`page_size`, default 16; 1 gives token-level)
rather than upstream's token-level tree with GPU radix kernels;
attention is the vLLM subset's reference forward over paged KV; LPM/FCFS
+ chunked prefill + retract but no overlap schedule or DFS-weight;
`n = 1` only (parallel sampling rejected honestly); no frontend
language, speculative decoding or structured output; single process /
single engine thread; stdlib HTTP server, no FastAPI/ZMQ. Unsupported
`Engine`/`ServerArgs`/`sampling_params` fields raise
`TypeError`/`ValueError` at construction — never a silent mis-compute.

## 34.2 RadixAttention and the cache-aware scheduler

The vLLM subset already pages the KV cache; SGLang's contribution is
*sharing* those pages through a tree and *scheduling* around the tree:

- **Radix tree over pages.** Token ids are keyed into a radix tree at
  page granularity. A full page enters the tree only after its K/V is
  computed; running requests lock-ref their matched path so eviction
  cannot pull pages out from under a live sequence. Eviction is LRU over
  unlocked leaves (a node is evictable only when its whole subtree is
  unlocked), cascading upward. Insertion deduplicates: a private page
  equal to a tree page is freed and the tree block adopted.
- **Prompt *and* output stay cached.** When a request finishes, its
  computed pages — prompt and generated tokens alike — remain in the
  tree, evictable but matchable. A follow-up turn (or a different
  request with the same system prompt) matches the prefix and skips
  recomputation; `meta_info.cached_tokens` reports the skip.
  `disable_radix_cache=True` turns matching off and frees pages on
  finish.
- **Cache-aware admission.** With `schedule_policy="lpm"` (default) the
  waiting queue is ordered by longest cached prefix (FCFS breaks ties),
  so cache-hot requests jump the queue; `"fcfs"` keeps strict arrival
  order. Admission matches the prefix, checks the page pool can fit the
  remainder, and on failure *unmatches* without freeing tree-owned
  pages. Chunked prefill budgets long prompts across steps;
  `max_running_requests` caps the batch.
- **Retract preemption.** When a decode step cannot allocate its next
  page, the scheduler retracts a running request: its computed full
  pages are cached into the tree, the request returns to the waiting
  queue with `num_computed_tokens = 0` — and re-admission normally hits
  its own cached prefix, so preemption costs a re-match, not a full
  re-prefill.
- **Serving concurrency.** As in the vLLM subset, the HTTP server holds
  a global lock **per engine step**, not per request: HTTP threads
  parse/serialize concurrently while every `engine.step()` is
  serialized (the torch subset and KUDA contexts are single-threaded).
  Concurrent requests interleave their decode tokens through one
  cache-aware scheduler.

## 34.3 Building and running

```sh
# from the repository root: SGLang installs the pure-Python sglang
# package into site-packages; it auto-builds vLLM (which auto-builds
# PyTorch/kuda and drives the python port's torch-ext/vllm-ext targets)
# when absent. There is no sglang-ext target — no C module of its own.
make -C porting.qemu/system ARCH=aarch64 HW=virt projs Python PyTorch vLLM SGLang
make -C porting.qemu/system ARCH=aarch64 HW=virt sd

# in the guest
python3 /data/test/sglang/run_all.py        # 39 tests (radix cache + scheduler + engine)
python3 /lib/python3.12/site-packages/sglang/examples/generate.py MODEL --device kuda
python3 -m sglang.launch_server --model-path MODEL --host 0.0.0.0 --port 30000
```

`projects/Makefile` orders `SGLang: Python vLLM` (vLLM already pulls
PyTorch). The entrypoint is a **module**, exactly as upstream launches
it: EwokOS execs only ELF images (no `/bin/sh`, no shebang), so
`python3 -m sglang.launch_server` is the entrypoint. From another
machine, point an OpenAI-compatible client at `http://HOST:30000/v1`,
or use the native `/generate` route.

## 34.4 Verification

- **SGLang host suite**: 39 unittest cases — radix cache (page-aligned
  match/insert, lock refs vs eviction, dedup, LRU order, cascading leaf
  eviction, flush, disabled mode), scheduler (LPM queue-jumping, FCFS
  head blocking, chunked prefill budget, running cap, decode page
  boundaries, retract + cache-hit re-admission, output-page caching),
  engine (greedy vs the pure-Python reference forward shared with the
  vLLM suite, GGUF pair-RoPE, gemma2 fixture inheritance — post-norms +
  softcaps from the vLLM trait table — plus radix reuse
  `cached_tokens`, cache/no-cache
  sampling equivalence, stop strings, capacity cap, seeded determinism,
  batching invariance, input_ids, flush_cache, cpu↔kuda, chat, honest
  rejections).
- **HTTP protocol (host)**: `scripts/test_http.sh` drives a real
  subprocess server — health/model_info/server_info, `/generate` schema
  + determinism + radix reuse + flush_cache + input_ids + cumulative
  SSE, OpenAI models/chat/completions non-stream + SSE, usage
  arithmetic, 400/404 handling, concurrent batching (16 checks).
- **vLLM regression**: the vLLM subset's 82-test host suite stays green
  underneath (two pre-existing KUDA CPU-sim guard bugs in `fence.cu` /
  `q46k_gemv.cu` were fixed along the way).
- **Guest (QEMU virt, aarch64)**: `/data/test/sglang/run_all.py` ran the
  same 39 cases in-process — `Ran 39 tests ... OK` on cpu and kuda; the
  fixtures/oracle come from the shared `/data/test/vllm` suite. The
  server was additionally verified host→guest over QEMU user-net
  hostfwd: `/health` (200), `/get_model_info`, `/get_server_info`,
  `/generate` (deterministic greedy; a repeat call reports
  `cached_tokens=4` radix reuse), `/flush_cache` (`flushed_pages=3`),
  `/v1/models`, `/v1/completions`, `/v1/chat/completions`, and both SSE
  modes (cumulative native `/generate`, delta chat chunks).
- **Real board (8gen3, Adreno 690)**: the pure-Python package and test
  suite were deployed onto a board already running the torch/vLLM
  stack; `/data/test/sglang/run_all.py` ran the same 39 cases
  in-process — `Ran 39 tests ... OK` (2.98 s), including the cpu↔kuda
  equivalence. The server was verified host→board over WLAN with 17/17
  checks: health/model_info/server_info, greedy determinism, radix
  reuse (`cached_tokens=4`), flush_cache reset, input_ids, cumulative
  native SSE, OpenAI models/completions/chat (non-stream + delta SSE),
  usage arithmetic, 400/404. The board's `_torch.so` links the portable
  KUDA CPU-sim runtime (device name `EwokOS KUDA sim (CPU)`), so `kuda`
  there is the same simulation backend as on QEMU; loading a BSP
  operator image via `TORCH_KUDA_IMAGE` requires a BSP-linked KUDA
  runtime — the Adreno path of the native `llm`/kudacc stack
  ([31](31-kudacc.md)). Re-verified with the device-resident-generation
  stack (device-only torch storages, chunked-upload GGUF loader,
  `attn_output`/`attn_o` name alias): the rebuilt aarch64 CPU-sim
  `_torch.so`/`_vllm.so` and all three packages were deployed with
  per-file md5 verification — `Ran 39 tests ... OK` (0.961 s), the
  vLLM guest suite `Ran 67 tests ... OK` (5.5 s), and 16/16 host→board
  HTTP checks including page-granular radix reuse (`cached_tokens=80`
  on a 90-token prompt), a clean 400 for over-context prompts, and
  cumulative SSE. Re-verified on 2026-12-26 after the vfs/vfsd/sdfsd/shell
  fixes: `/data/test/sglang/run_all.py` passes again (39 cases, cpu↔kuda
  included), alongside the torch subset suite ([29](29-pytorch.md)).
- **Real GPU board (Strix Halo, Radeon 8060S gfx1151)**: the same 39
  cases ran on the *actual GPU* — `TORCH_KUDA_IMAGE=/lib/kuda/ops.gfx1151`
  with a BSP-linked `_torch.so` whose KUDA backend rides g2dd's CL
  transport (`CL_DISPATCH_KARG`), so compute coexists with the live GUI
  instead of taking the GPU exclusively. `Ran 39 tests ... OK` in
  0.939 s (device `AMD Radeon 8060S (gfx1151, Strix Halo)`); torch
  `matmul` correctness was checked separately (ones(256)² = 256 exact,
  arange(4)² matches a pure-Python reference). `g2dd` idles at 0% CPU
  before and after, and the window system keeps rendering throughout
  ([28.6](28-kuda.md)).
- **Device-resident 1B end-to-end (same board)**: `sglang.Engine` with
  `--device cuda` loads a real ~800 MB GGUF (Llama-3.2-1B, `/llama.gguf`)
  fully into the kernel's `sys_dma` device memory — weights, KV cache and
  rope tables never enter the process heap, streamed in by the vLLM
  subset's chunked device loader ([30.2](30-vllm.md)). Model load takes
  ~28 s; offline greedy decode of the "Count" prompt matches the native
  Linux vLLM reference (2.78 s generate). `python3 -m
  sglang.launch_server --model-path /llama.gguf --device cuda` then
  serves the same model over the network: `/health`, `/get_model_info`
  and `/generate` verified host→board — a 24-token `/generate` returns
  the reference continuation exactly, three consecutive requests return
  identical text (device-memory recycling is stable), the python3
  process stays at 43 MB heap / 2 MB shm, and the GUI stays alive
  throughout.

Guest loopback HTTP *clients* are limited by the EwokOS TCP stack, so
in-guest server verification is host→guest as for the vLLM subset; the
server binds a concrete host:port through a `server_bind` override that
skips the unsupported `getsockname()`/`getfqdn()` queries. One
guest-only bug was found and fixed during verification: the guest vLLM
test helpers insert their own directory at `sys.path[0]`, shadowing
this suite's same-named `test_*.py` modules during unittest discovery —
the SGLang helpers now restore `sys.path` after loading them.

## 34.5 Why this milestone matters

- **A second serving framework, zero new C.** `from sglang import
  Engine` and `python3 -m sglang.launch_server` run on the same static
  stack with *no* new C module, no new extension target — the entire
  SGLang-specific layer is pure Python importing `vllm`. The layering
  (KUDA → PyTorch → vLLM → SGLang) composes instead of duplicating.
- **Prefix reuse is the differentiator.** The radix tree turns repeated
  system prompts and multi-turn chat from re-prefill into cache hits,
  and the LPM scheduler + retract preemption are built around that
  fact — the defining SGLang ideas, running on a microkernel.
- **Standard API, standard formats.** Upstream-shaped `Engine` results,
  the native `/generate` contract and the OpenAI routes mean clients
  written for upstream SGLang work against EwokOS unchanged, over the
  same GGUF/HF/npz weights the vLLM subset loads.

---

The serving layer underneath is [30 vLLM on KUDA](30-vllm.md), the
framework [29 PyTorch on KUDA](29-pytorch.md) and the compute layer
[28 KUDA](28-kuda.md); unfamiliar abbreviations are in the
[glossary](99-glossary.md).