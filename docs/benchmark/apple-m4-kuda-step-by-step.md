# Apple M4 kuda Step by Step: Build, Deploy, Decode Benchmark and Expected Results

> Language: **English** | [中文](apple-m4-kuda-step-by-step.zh.md)

Board: Apple M4 (AGX G16G GPU) running EwokOS, booted UEFI → ANS2 NVMe ext3 rootfs. The flow is:
**build → scp deploy → correctness suite → synthetic model → bit-exact ids gate → benchmark →
per-job cost probe**. Pitfalls are collected in chapter 7; the main flow only says what to do.

- The machine directory is `hardwares/apple/m4`. The board port itself (UEFI, NVMe, display, RTKit)
  is documented in the wiki chapter "kudacc"; this page covers the kuda/kudacc compute stack.
- The numbers in chapter 5 come from the **2026-12-29/30 decode optimization campaign**, final
  clean build (all campaign diagnostics stripped): `ops.m4` md5 `57a3f33bd76bffb2b4f538112caf8c06`
  (70 kernels, 915258 bytes), `llm` md5 `fca9d59b7fad53a5a6e1a6957297e280`.
- Headline: synthetic llama decode **tg127 204.2–206.0 tok/s vs the 28.19 tok/s campaign baseline
  (7.2×)**, greedy token ids bit-exact at every optimization step.

---

## 1. Prerequisites

| Item | Requirement |
|---|---|
| Cross toolchain | `aarch64-none-elf-*` (Arm GNU Toolchain, `brew install --cask gcc-aarch64-embedded`) |
| Host tools | `clang`/`clang++` (host shader compiler), `ccache` optional |
| Board | EwokOS up, `g2dd` running, reachable over SSH (`root`/`root`); this campaign used `10.91.9.112` |
| Repo | full checkout with `hardwares/` and `projects/` submodules; all commands below run from the repo root |

The Apple9 compute subset (what the M4 AGX firmware path accepts) has **no shared memory, no warp
shuffle, no barriers**; kernels use only SSBO pointers, atomics and grid-stride loops. Every split
kernel in this campaign is designed around that constraint.

---

## 2. Build

### 2.1 M4 test stack (ops.m4 / kuda_vec_add / kuda_jobcost / llm)

```bash
# from the repo root; m4 makefiles resolve the SDK through ewokos=
make -C hardwares/apple/m4/system/libs/kuda \
     ARCH=aarch64 HW=macmini.m4 ewokos=$PWD MAKEINC_DIR=../../ all test jobcost
# -> "ops_all.m4k: 70 kernels (17 omitted), 915258 bytes"

# llm: must be built gguf -> tok -> engine -> bin (each lib installs headers into the SDK)
for d in gguf tok engine; do
    make -C projects/llm/libs/$d ARCH=aarch64 HW=macmini.m4 ewokos=$PWD
done
make -C projects/llm/bin/llm ARCH=aarch64 HW=macmini.m4 ewokos=$PWD
```

| Artifact | Produced at (under `system/build_aarch64/m4/rootfs/`) |
|---|---|
| `ops.m4` | `lib/kuda/ops.m4` |
| `kuda_vec_add` | `bin/kuda_vec_add` |
| `kuda_jobcost` | `bin/kuda_jobcost` |
| `llm` | `bin/llm` |

`ops.m4` carries **70 of the 87 shared ops kernels**; 17 are omitted because they need features
outside the Apple9 subset (shared memory / shuffle / barriers). The image loads into a 2 MiB
dynamic code region in `g2dd` with content-hash shader dedup.

### 2.2 What the optimized image contains

All split paths are **default-on for AGX** (gated on the device name) with per-feature env
opt-outs (chapter 6):

- `q4k_gemv_sk` / `q6k_gemv_sk` + `gemv_sk_red`: split-K GEMV, S=2..8 partials per row, one serial
  reduce kernel per launch group (the reduce order is fixed, so partials sum bit-identically).
- `rmsnorm_ss` / `rmsnorm_inv` / `rmsnorm_apply`: chunked sum-of-squares rmsnorm.
- `gqa_scores` / `gqa_sm_max` / `gqa_sm_exp` / `gqa_sm_sum` / `gqa_sm_apply` / `gqa_out`: grouped
  attention with a bit-identical split softmax (parallel exp precompute + ascending-p serial sum).
- residual add routed through `vec_add` + split rmsnorm instead of the serial thread-0
  `add_rmsnorm` body (the single biggest win after split-K, see 5.2).
- parts argmax (`LLM_ARGMAX_PARTS`).

---

## 3. Deploy to the board

```bash
R=system/build_aarch64/m4/rootfs
scp $R/lib/kuda/ops.m4   root@10.91.9.112:/tmp/ops_opt5.m4
scp $R/bin/kuda_vec_add  root@10.91.9.112:/tmp/kuda_vec_add
scp $R/bin/kuda_jobcost  root@10.91.9.112:/tmp/kuda_jobcost
scp $R/bin/llm           root@10.91.9.112:/tmp/llm_final
```

Then on the board (nsh):

```sh
chmod 755 /tmp/kuda_vec_add /tmp/kuda_jobcost /tmp/llm_final
md5 /tmp/ops_opt5.m4 /tmp/llm_final     # must match the host md5s before any measurement
```

- **`chmod +x` is a silent no-op in nsh** — the file stays `----------` and exec fails with
  "inexecutable!". Always `chmod 755`.
- `/tmp` on this image is persistent across reboots (verified), but treat it as scratch: re-verify
  md5 after any reboot before trusting a binary.

---

## 4. Run

### 4.1 Correctness suite

```sh
/tmp/kuda_vec_add /tmp/ops_opt5.m4
```

Healthy output ends with `APPLE M4 AGX KUDA vec_add PASS`; the device line reads
`Apple M4 GPU (AGX G16G)`.

### 4.2 Synthetic model + bit-exact ids gate

```sh
/tmp/llm_final --synth /tmp/small.gguf E=1024 L=4 KV=4 HD=64 FF=4096 V=4096 CTX=256
/tmp/llm_final --gen-ids /tmp/small.gguf 100,120,140,160,180,200,220,227 96 --cubin /tmp/ops_opt5.m4
```

`--gen-ids` prints an `ids:` line with all 96 greedy output ids. **The gate for every optimization
step: the `ids:` line must be byte-identical between the baseline and the optimized binary**
(chapter 5.1 has the reference sequence). `CTX=256` so `pp128+tg128` fits the trained ctx.

### 4.3 Benchmark

```sh
/tmp/llm_final --bench /tmp/small.gguf --pp 128 --tg 128 --cubin /tmp/ops_opt5.m4
```

Run it twice back-to-back; expect tg within ~1% between runs. Do **not** add `--prof` for the
headline number (7.4).

### 4.4 Per-job cost probe

```sh
/tmp/kuda_jobcost /tmp/ops_opt5.m4
```

Prints the usleep wake cost, trivial-job batched sweeps (marginal per-job chain cost + submit
round-trip intercept), a 1M-element streaming sweep, and the decode-shape per-kernel marginal
costs used in 5.4.

### 4.5 A/B toggles

nsh drops `VAR=x cmd` prefixes — set variables with `export`:

```sh
export LLM_GEMV_SPLIT=0; /tmp/llm_final --bench /tmp/small.gguf --pp 128 --tg 128 --cubin /tmp/ops_opt5.m4
export LLM_GEMV_SPLIT=1
```

The ABBA discipline used throughout the campaign: A(baseline) B(opt) B(opt) A(baseline) in one
boot, so drift cannot masquerade as a win.

---

## 5. Expected results (measured 2026-12-29/30, final clean build)

### 5.1 Correctness

- `kuda_vec_add`: full suite **PASS** (`APPLE M4 AGX KUDA vec_add PASS`).
- `--gen-ids` reference ids (identical on every campaign build, baseline → final):

```
ids: 342 3977 3977 3977 3977 3977 3977 3977 3977 3977 1019 3977 3977 3977 3977 3977 3977 1019 3977 1019 1019 3977 1019 3977 1019 3977 3977 3977 1019 3977 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 684 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 3977 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 3977 1019 1019 1019 1019 1019 684 1019 4066 1019 684 1019 1019 684 1019 1019 4066 4066 4066 4066 4066
```

- Final build: `genids: rc=0 prompt=8 out=96`, decode **224.18 tok/s**, kernel launches **12778
  over 104 tokens (122.9/token, prefill included)** — the same launch count as the
  diagnostics-instrumented build, proving the cleanup changed no dispatch behavior.

### 5.2 The campaign ladder (ABBA-verified, ids bit-exact at every step)

| Step | tg127 tok/s | Evidence |
|---|---|---|
| Campaign baseline (serial GEMV, fused bodies) | **28.19** | A side of the split-K ABBA |
| + split-K q4k/q6k GEMV + serial partial reduce | **98.58** (+250%) | ABBA 28.19 → 98.58 |
| + split rmsnorm + parts argmax | ~112.5 | A side of the add-rms ABBA |
| + residual add via vec_add + split norm (replaces serial thread-0 `add_rmsnorm`) | **190.20** (+69%) | ABBA 112.55 → 190.20; toggle off reproduces 112.99 |
| + bit-identical split softmax | **204.45** (+1.9%) | ABBA 200.59 → 204.45 |
| Final clean build (diagnostics stripped) | **204.18 / 205.96** | two back-to-back bench runs |

Final clean build, both runs: **pp128 218.17 / 215.78 tok/s**, **tg127 204.18 / 205.96 tok/s**.

The serial `add_rmsnorm` lesson: the kernel-sum-vs-token gap (~3.2 ms/token) hid in a thread-0
serial reduction that batched kernel sweeps attributed to "overhead". Always close the
kernel-sum vs end-to-end gap before believing a roofline.

### 5.3 Streaming wall vs GEMV (roofline)

- `vec_add` 8 MiB × 3 buffers streaming wall: **35.3 / 47.7 / 53.9 GB/s** across runs.
- Split-K GEMV weight traffic: **~15–17 GB/s**.
- The residual ~2–3× gap is **structural to the Apple9 subset**: no shared memory and no shuffle
  force per-thread scalar accumulation and global-atomic partials. Both levers that could close
  it were measured and falsified (5.5). Within the subset this is the practical optimum; a real
  1B-model decode is pending a donor board (Strix Halo measures 247.3 tok/s on Llama-3.2-1B
  Q4_K_M for context).

### 5.4 Decode-shape per-kernel marginal cost (`kuda_jobcost`, batched)

| Kernel (shape) | µs/launch |
|---|---|
| q4k gate/up GEMV (N=4096, K=1024, S=4) | 137.5–154 |
| q4k down GEMV (N=1024, K=4096, S=8) | 157–161 |
| q6k up GEMV (N=4096) | 203–207 |
| q proj GEMV (N=1024, K=1024, S=4) | 52–59 |
| `gemv_sk_red` | 5.8 |
| `rmsnorm_ss` / `_inv` / `_apply` | 10.6 / 12.6 / 5.8 |
| gqa scores / softmax / out | 24.3 / 70.9 / 46.5 |
| parts argmax | 5.7 |

Marginal per-job dispatch cost inside a batched Work: **~6.3 µs/job**; single-submit sync round
trip ~322 µs fresh (7.4). GEMV is ~80% of the token time.

### 5.5 Measured-and-rejected levers (do not retry without new evidence)

| Lever | Result | Verdict |
|---|---|---|
| `sk64` finer split-K chunks (more threads) | neutral at the real FF=4096 shape (165 vs 158 µs); the K=2816 probe "win" was last-chunk remainder imbalance | reverted, md5-identical to baseline |
| `q4k_gemv_sk_mr` interleaved 2-row (x-reuse) | qproj 94.8 vs 58.4 µs, down 170.7 vs 159.0, gate 179.5 vs 137.7; 16 B/thread spill | reverted |
| `q4k_gemv_sk_mr2` sequential 2-row (no spill, L1-hot x) | qproj 102.8 vs 58.4 µs, down 203.6 vs 159.0, gate 219.2 vs 137.7 | reverted; falsifies the x-traffic hypothesis — GEMV is thread-count/latency-hiding bound |
| `LLM_SPEC=1` prompt-lookup speculative decode | 0 drafts on this workload (generated ids never repeat prompt n-grams) | neutral, opt-in only |

Both reverts were proven byte-identical: `ops.m4` md5 returned to `57a3f33b…`, `kuda_jobcost` to
`132a2bb2…`.

---

## 6. Environment toggles (all default-on for AGX; `0` = opt out)

| Variable | Controls |
|---|---|
| `LLM_GEMV_SPLIT` | split-K q4k/q6k GEMV + partial reduce |
| `LLM_RMS_SPLIT` | chunked sum-of-squares rmsnorm |
| `LLM_ADD_RMS_SPLIT` | residual add via vec_add + split norm (default 1) |
| `LLM_GQA_SPLIT` | grouped no-smem attention split |
| `LLM_GQA_SM_SPLIT` | bit-identical split softmax inside gqa |
| `LLM_ARGMAX_PARTS` | parts argmax preference |
| `LLM_SPEC` | opt-in prompt-lookup speculative decode (neutral here) |
| `LLM_GEMM_SK` | split-K multi-x q4k/q6k prefill GEMV (§9; default on for AGX) |
| `LLM_GEMM_MX` | naive weight-reuse multi-x GEMV (§9; proven regression, kept only as fallback when sk is off) |
| `LLM_GQA_ROWS_SPLIT` | batched causal prefill attention rows (§9; default on for AGX) |

Toggling any of them off must reproduce the corresponding baseline throughput **and** the same
ids — that is the ABBA gate.

---

## 7. Pitfalls

1. **nsh quirks**: `chmod +x` silently no-ops (use `chmod 755`); there is no `tail` (use
   `grep`/`head`); `VAR=x cmd` prefixes are dropped (use `export VAR=x; cmd`); single quotes
   inside double-quoted ssh command strings get mangled — upload a script instead.
2. **md5 gate after every deploy and every reboot.** The device shell and sshd have silently
   defeated binary swaps before; a stale binary invalidates a whole measurement session.
3. **Probe shapes can lie.** The sk64 "win" existed only at K=2816 (nb=11, S=8 → imbalanced last
   chunk); at the deployed FF=4096 shape it was neutral. Always re-measure at the real shape.
4. **`--prof` / sync-each distorts single-job state.** A fresh single-job Work sync round trip is
   ~322 µs but degrades to ~3 ms in the sync-each probe state; batched decode is immune. Never
   quote `--prof` numbers as the headline throughput.
5. **Latent board drop**: the `perf_copy_latency` 4 MiB path in the suite has triggered
   non-deterministic board drops (ssh exit 255) in some boots. If the board drops, stop device
   work, reboot, re-verify md5s, and continue — `/tmp` artifacts survive.
6. **`llm` needs an explicit `--cubin`** pointing at the deployed image; the default `ops.cubin`
   resolves relative and fails to load.
7. **`--bench` clamps ctx to the model's trained ctx**: synth with `CTX=256` so `pp128+tg128`
   fits; omitting `--ctx` auto-sizes to `pp+tg+64`.
8. **A running 3D app halves decode throughput.** With the GUI compositor plus a Vulkan app
   (`towerbuilder`) alive, the *known-good* `llm_final`+`ops_opt5.m4` baseline measured tg127
   **91.9** instead of 204. Closing the 3D app restored 204.25 the same minute. Always `ps` for
   GPU contenders and close them (with the user's go-ahead) before trusting a number; a depressed
   baseline is environmental contention until proven otherwise.

---

## 8. Compiler-codegen gain to ~297 tok/s; wide-load and shuffle levers closed (2026-12-30)

### 8.1 Current verified throughput (gain isolated to the image)

Rebuilt the canonical image with the current `agxcompiler`
(`make -C hardwares/apple/m4/system/libs/kuda ARCH=aarch64 HW=macmini.m4 … all`) and the m4 `llm`:

| Artifact | md5 | Size | Kernels |
|---|---|---|---|
| new `ops.m4` | `704df4ea874e4ba02263fc6dbdded4a9` | 735786 B | 71 |
| new `llm` | `a88782b54c88fe5a4b06b17bca0f0c77` | 753576 B | — |
| old `ops_opt5.m4` | `57a3f33b…` | 915298 B | 70 |
| old `llm_final` | `fca9d59b…` | 753104 B | — |

Quiet-board ABBA on the new image+binary (`--pp 128 --tg 128`, two runs each):

| Gate | tg127 tok/s | pp128 tok/s |
|---|---|---|
| `LLM_GEMV_W=0` (default) | 296.71 / 297.55 | 303.50 / 302.88 |
| `LLM_GEMV_W=1` (`sk_w`) | 293.86 / 295.03 | 302.23 / 302.46 |

Attribution (same quiet board, `LLM_GEMV_W=0`):

| Binary × Image | tg127 | pp128 |
|---|---|---|
| old `llm_final` × old `ops_opt5` (reference) | 204.25 | 217.74 |
| new `llm` × old `ops_opt5` | 205.64 | 216.83 |
| old `llm_final` × new `ops.m4` | 295.85 | 304.36 |

The **+45% gain lives entirely in the image** (compiler codegen): the new image is *smaller*
(735786 vs 915298 B) yet ~1.45× faster, with the llm binary essentially neutral. Correctness:
greedy `ids:` line **bit-exact** vs the reference for both gate-off and `sk_w` gate-on, identical
launch count **12778**, and `kuda_vec_add /tmp/ops_e2e.m4` ends `APPLE M4 AGX KUDA vec_add PASS`
with **0 FAIL**. Headline: synthetic llama decode **tg127 ~297 / pp128 ~303 tok/s** (10.5× the
28.19 campaign baseline).

### 8.2 Wide-load split-K `q4k_gemv_sk_w` — neutral at the real shape

`LLM_GEMV_W=1` routes q4k decode through the 128-bit-load twin `q4k_gemv_sk_w`. At the deployed
synthetic shape (FF=4096) it is **~1% slower** than scalar `q4k_gemv_sk` (tg 294.4 vs 297.1 avg),
bit-exact ids. This confirms the roofline verdict (5.3): GEMV is thread-level latency-hiding bound,
not load-width bound — wider loads do not move real-shape decode. The kernel stays **default-off**
(`LLM_GEMV_W=0`); it is retained as an opt-in probe, not a shipped speedup.

### 8.3 SIMD shuffle — register-cache blocker proven, gated fail-closed

The Apple9 engine carries a `{window}shuffle*` encoding (`AGX_APPLE9_ENC_SHUFFLE`, xor/up/down),
but lane-pattern probes on G16/M4 proved the exchange reads its source from the register **cache**,
not the register file: load-fed sources read 0 (empty cache line), ALU-fed sources read stale ramps
from prior kernels, and the src hint does not select register-file vs cache (hint 1==2==3 return
byte-identical stale content). The tiny engine's compact-ALU/authored-load producers never write
that cache. A full-form bitop IOR with `dst.cache=1` (the full driver's `agx_opt_register_cache`
bridge) was built, byte-verified and device-tested — it did **not** fix it on this hardware, and was
reverted. Shuffle stays fail-closed (`KUDACC_M4_SHUFFLE`, default off; `subset_skip` reject stands).
With the gate off, `ops.m4` is byte-identical with or without the encoding present (md5 `704df4ea…`),
so the shipped path is unaffected. Closing this needs a working register-cache publish path, not
kernel tuning.

### 8.4 Roofline at the real decode shapes (new compiler, `kuda_jobcost`)

`kuda_jobcost /tmp/ops_e2e.m4` (md5 `b5466c2a…`), batched N=128, S=8, ABBA per shape; weight
traffic `nr*(kk/256)*144` bytes:

| Llama-3.2-1B shape | `sk` GB/s | `sk_w` GB/s |
|---|---|---|
| q/o 2048×2048 | 28.7 | 28.7 |
| k/v 512×2048 | 18.5 | 18.5 (launch-bound) |
| gate/up 8192×2048 | 32.3–32.5 | 32.6–32.7 |
| down 2048×8192 | 33.3 | 33.3 |

Safe streaming wall `vec_add` 4MB×3 (valid `now_ms` timing, not the suite's quantized perf timer):
**72.2 GB/s** (174.3 µs/launch). `q4k_gemv_sk_ws` is absent in the gate-off image (skipped).

Read-out: at the real shapes the larger row counts give 4×+ more threads than the small synthetic,
so scalar split-K already hides load latency and reaches **28–33 GB/s**; wide loads add ≤0.5%
(re-confirms 8.2 with the new compiler). Against the 4MB×3 wall (~72 GB/s; the historical 8MB×3
DRAM wall is 35–54 GB/s, so the 4MB figure is partly cache-assisted) there is roughly **2×
structural headroom**, and it sits in the reduction/atomic structure — i.e. behind the blocked
shuffle/smem subset levers, not load width. ~297 tg synthetic is the practical subset optimum;
the remaining gap is compiler-subset work, not kernel tuning.
---

## 9. Prefill campaign: pp≈tg root cause and the +50% fix (2026-12-30)

User report: "prefill should be far faster than tg", yet pp128 ≈ tg127 ≈ 300.

### 9.1 Root cause (proven, two layers)

1. **No batched prefill kernels in the Apple9 image.** The no-smem/no-shuffle subset omits
   every `gemm`/`gemvc*`/`prefill_rows` kernel, so `w_gemvN` and `k_gqa_rows` fall back to
   serial per-token launches — prefill *is* decode by construction.
2. **Plain llama `forward_batch` never called `w_gemvN` anyway**: it looped per-token
   `w_gemv` for every projection. Rerouted q/k/v/o/gate/up/down/head through `w_gemvN`
   (selftest 1582/0, throughput-neutral with all batched gates off).

Red herring closed on the way: the p48/p64 "crash" was the kernel exec cmdline cap
(`PROC_INFO_MAX_CMD_LEN` = 256) failing `exec` silently — not a GPU bug. Fixed with a libc
`E2BIG` guard + shell exec error print; long specs must go through script files
(`/tmp/shell_fix /tmp/script.sh`).

### 9.2 What regressed and what worked

- **Naive weight-reuse mx** (`q4k_gemm_mx`, one thread per row × 4 tokens): pp 275 < 302 —
  a regression. The scalar full-row dot is latency-bound (~1.35 GB/s); 4× weight reuse
  cannot compensate. Kept as fallback only (`LLM_GEMM_MX`, shadowed by sk).
- **Split-K multi-x** (`q4k_gemm_sk`/`q6k_gemm_sk` + `gemm_sk_red`): thread per
  (row, K-chunk, tile-of-4-tokens) — decode-level K-parallelism *plus* weight amortization.
  Quiet ABBA: pp128 302.7/302.3 → 404.1/411.0 (**+35%**), tg neutral, ids bit-exact.
  Gate `LLM_GEMM_SK` (AGX default on). Must gate on `!q4_packed` (gemvr repack layout).
- **Batched causal attention rows** (`attention_gqa_rows_{scores,sm_max,sm_exp,sm_sum,
  sm_apply,out}`): six no-smem grid-stride phases mirroring the decode split trio with the
  same per-row FP order (d ascending dot, p ascending max/exp/sum/apply/out) — each row is
  bit-identical to its serial decode launch, but T rows ride one launch per phase. Row t
  attends plen+t KV entries; scratch sub-batches by a 1M-float (4 MiB) budget. Gate
  `LLM_GQA_ROWS_SPLIT` (AGX default on). Prefill chunk cap raised 8 → 32 when sk/mx kernels
  exist (clamped by the 16M-float (64 MiB) sk-partials budget).

### 9.3 Final quiet-board ABBA (baseline `llm_e2e`+`ops_e2e.m4` vs `llm_rows`+`ops_rows.m4`)

| Run | pp128 tok/s | tg126 tok/s |
|---|---|---|
| A1 baseline | 299.99 | 295.32 |
| B1 rows+sk | **453.55** | 295.20 |
| B2 rows+sk | **451.02** | 294.06 |
| A2 baseline | 302.94 | 294.15 |

**pp +50%** (301.5 → 452.3 avg), tg neutral. Correctness: genids bit-exact vs baseline —
p16 (spec 100..115, 16 out) ids `1019 3977 …`, p64 (spec 0..63, 8 out) ids `681 342 3977 …`;
launches p16 3285 → 2146, p64 6271 → **1277** (4.9× fewer); genids prefill p16 233 → 413,
p64 292 → 426 tok/s. Artifacts: `/tmp/llm_rows` md5 `5143ac0bfd4cec63ff92775d82bd0127`,
`/tmp/ops_rows.m4` md5 `d904c0b5f3c1053cd64fa3506b1c91ac` (82 kernels, +6 rows phases).

### 9.4 Profile shift (`--prof` pp128; sync distorts absolutes, shares are the signal)

| Category | before (sk image) | after (rows image) |
|---|---|---|
| attention | 3072 calls, 1153.6 ms, **56.1%** | 120 calls, 52.4 ms, **10.0%** |
| gemv q4k | 424.7 ms, 20.6% | 247.3 ms, 47.3% |
| gemv q6k | 176.2 ms, 8.6% | 88.6 ms, 17.0% |
| emb row | 67.1 ms, 3.3% (128 serial launches) | 66.6 ms, 12.7% (still serial) |
| total kernel time | 2060 ms | 522.6 ms |

Remaining pp anchors, in order: sk GEMV reads weights ceil(T/4)× per T-token chunk (4×
amortization at TT=4; larger token tiles need more named-scalar accumulators — Apple9
rejects local arrays), and the 128 serial `emb row` launches (a batched gather would remove
~12% of prof time). pp/tg is now 1.53×; on this 4-layer synthetic the per-row norms/rope and
launch floor keep the realistic ceiling near ~2× tg — real models with larger batched
matmuls show the usual pp≫tg.

Sim note: with `LLM_GQA_ROWS_SPLIT=1` the host selftest shows 9 tolerance-only pair==incr
diffs (≤6.1e-5) because sim decode uses the `gqa3` butterfly twin while the rows kernels
keep ascending order; the device image omits `gqa3`, so device decode and rows are
bit-identical (standalone probe: 0/512 bit mismatches). All greedy/token checks pass.


---

## 10. Real Llama-3.2-1B bring-up and GPU VA window collision fix (2026-12-30)

Real-model test: Llama-3.2-1B-Instruct Q4_K_M (0.75 GiB on device), 16 layers, 2048 embd,
8192 FF, vocab 128256, 16 Q6_K/Q4_K layers. Synthetic tests above were bit-exact, but the
real model initially produced `!`/garbage tokens with intermittent NaNs and `1e9`-scale
logits.

### 10.1 Root cause: kllm GPU VA base overlapped AGX 2D alias slots

- `kuda` mapped every device allocation at `M4_GPU_VA_BASE = 0x4000000000+`.
- AGX 2D buffer aliasing also uses `AGX_ALIAS_BASE = 0x4000000000` (DST/SRC/TMP variants
  occupy `0x4000000000..0x40c0000000`, 64 MiB per variant).
- When the desktop/compositor remapped a 2D buffer into an alias variant, its PTE update
  silently overwrote the kllm weight/activation PTE at the same VA (`agx_kllm_map` only
  checks alignment and range, not cross-window overlap).
- Typical symptoms: finite `d12` failure / random layer NaNs, and the output head
  (`token_embd` at the start of the bump window) reading 2D buffer bytes as Q6_K weights,
  producing huge logits. Small synthetic models stay below the first 64 MiB alias variant,
  which is why earlier synthetic gates passed.

### 10.2 Fix: disjoint GPU VA windows

| Window | Use |
|---|---|
| `0x3000000000..` | AGX fixed 2D/compute slots (DST/SRC/TMP/VOUT/.../PARAMS) |
| `0x4000000000..0x40c0000000` | AGX 2D alias variants (DST/SRC/TMP) |
| `0x5000000000..` | `bsp_m4_kllm` fixed role slots (Vulkan/CL) |
| `0x6000000000..` | `kuda` kllm device map bump window (**was `0x4000000000`**) |
| `0x8000000000..` | `projects/kllm` M4 arena (**was `0x4000000000`**) |
| `0x10000000000..` | AGX code region (below the 42-bit UAT ceiling) |

Changed: `hardwares/apple/m4/system/libs/kuda/src/backend.c` (`M4_GPU_VA_BASE`) and
`projects/kllm/src/backend/cpu_backend.cpp` (`KLLM_M4_ARENA_VA`).

### 10.3 Verification (fixed binary, board `10.91.9.68`)

- **Single-token BOS comparison vs `spark01` `llama-eval-callback`** (same GGUF):
  - `embd sum`: M4 `0.9484657` vs ref `0.948465`
  - `ffn_out-0 sum`: M4 `38.56914` vs ref `38.5802`
  - `result_norm sum`: M4 `-64.731` vs ref `-64.394`
  - `result_output` first 3: M4 `2.15485 / 2.78974 / 6.55613` vs ref `2.1410 / 2.7942 / 6.5551`
  - differences are FP association/accumulation order only; no NaNs and no `1e9` logits.
- **Greedy correctness**:
  - `The capital of France is` (16 tokens): ` Paris. The capital of France is Paris. The capital of France is Paris.` (same output on repeated runs)
  - `1+1=` (8 tokens): `2` / `2+2=4`
  - BOS single-token greedy id consistently `16309`.
- **Performance (real 1B model)**:

| Run | load | prefill | decode |
|---|---:|---:|---:|
| pp64 / tg31 | 2566.3 ms | 1676.6 ms (38.17 tok/s) | 960.9 ms (32.26 tok/s) |
| pp128 / tg63 run1 | 2564.7 ms | 3347.7 ms (38.24 tok/s) | 2001.8 ms (31.47 tok/s) |
| pp128 / tg63 run2 | 2039.1 ms | 3330.5 ms (38.43 tok/s) | 1991.8 ms (31.63 tok/s) |

~32 tok/s at ~0.75 GiB weights/token is ~24 GB/s effective bandwidth. Deployed artifacts:
`ops.m4` md5 `704df4ea874e4ba02263fc6dbdded4a9`, fixed `llm` md5
`8c6cac477220a5bcc1b039926699523d` (copied to board `/bin/llm` and `/home/root/llm`).
