# Orin Nano KUDA / LLM inference performance optimisation: measured record

> Language: **English** | [中文](orin-llm-perf-findings.zh.md)

Date: 2026-12-06
Platform: Orin Nano (GA10B, sm_87, 8 SM), EwokOS
Test vehicle: Llama-3.2-1B-Instruct (Q4_K), about 75 seconds per run

This document records measured data and the conclusions drawn from it. Anything inferred is
marked as such.

---

## 1. Optimisations delivered and verified

Full three-model re-measurement after the batched multi-x prefill GEMM, normalised per token.

| Model | Scenario | prompt tok | prefill tok/s | decode tok/s |
|---|---|---|---|---|
| Llama-3.2-1B | prose | 24 | 282 | 99.9 |
| | repeat sentence | 26 | 292 | 100.0 |
| | counting | 21 | 226 | 100.5 |
| | multi-turn dialog | — | — | 93.9 |
| Qwen3-4B | prose | 22 | 65 | 31.6 |
| | repeat sentence | 24 | 87 | 31.5 |
| | counting | 20 | 81 | 31.5 |
| | multi-turn dialog | — | — | 31.2 |
| Gemma4-E4B | prose | 22 | 48 | 21.1 |
| | repeat sentence | 25 | 60 | 21.1 |
| | counting | 21 | 49 | 21.2 |
| | multi-turn dialog | — | — | 20.6 |

### Scenario definitions

| Scenario | Actual prompt (this exact text is fed to the model) | Parameters | What it measures |
|---|---|---|---|
| prose | "Explain in one paragraph why the sky appears blue during the day." | `--ctx 512 --tokens 96` | high-entropy free text |
| repeat sentence | "Repeat this sentence five times: The quick brown fox jumps over the lazy dog." | `--ctx 512 --tokens 64 --ignore-eos` | low-entropy repetition, forced to generate all 64 tokens |
| counting | "Count from 1 to 30 separated by commas." | `--ctx 2048 --tokens 16` | short generation, long context |
| multi-turn dialog | 6 turns (`@dialog.txt`) | `--dialog --ctx 1024 --tokens 96` | decode after long accumulated context |

### Speed-up over the pre-optimisation baseline

Absolute prefill time reduction: Llama 197/212/174 → 85/89/93 ms (2.37×/2.41×/1.83×);
Qwen 675/735/617 → 341/276/248 ms (1.97×/2.73×/2.49×);
Gemma 830/1044 → 459/415 ms (1.91×/2.81×). Qwen decode +5.4% within the same boot.
All output text is correct.

### Patterns visible after normalisation

Decode is nearly identical across the three scenarios (Llama 99.9/100.0/100.5, Qwen 31.6/31.5/31.5,
Gemma 21.1/21.1/21.2) — each token reads a fixed amount of weights, so it is purely
bandwidth-bound and independent of content.

Prefill fluctuates a lot with batch alignment: Qwen's repeat sentence at 24 tokens = three full
batches (8+8+8) reaches 87 tok/s, while prose at 22 tokens = 8+8+6 (last batch only 6 columns)
drops to 65 tok/s. A partially filled last batch is a direct loss.

Batching only buys 2–2.9×, not 8×: at T=8 the weight traffic per token should theoretically drop
to 1/8, but the measured speed-up is only 2–2.9×; the difference is the bandwidth the multi-x GEMV
loses relative to the single-column GEMV (21.0 vs 69.4 GB/s).

### Notes on the data

- The multi-turn dialog has no prefill figure: the driver only reports the decode phase, and the
  three models completed a different number of turns (Llama reached turn 4, Qwen/Gemma only turn
  1), so the models are not directly comparable here.
- Gemma's three scenarios were each measured after a separate reset (loading the 4.64 GiB model
  twice in one boot fails with `device alloc failed`), so Gemma's three rows are not a same-boot
  comparison; Llama and Qwen were run within a single boot.
- Numbers are not comparable across boots (board drift is about 20%); only same-boot A/B counts.

---

## 2. Prefill breakdown (measured by ablation)

Baseline: Llama, 24 prompt tokens, `LLM_PB=8`, board after a reset, 79.3 ms.

| Component | Time | Share | Basis |
|---|---|---|---|
| gemv q4k | ~42.8 ms | 54% | ablation 51.0/94.0 ms (long-running board), scaled proportionally |
| gemv q6k | 15.6 ms | 20% | ablation BASE 79.3 → NOQ6 63.7 ms |
| rmsnorm | ~2.6 ms | 3% | ablation BASE 81.3 → NONORM 78.7 ms, smaller than BASE's 6.1% spread |
| rest | ~18.3 ms | 23% | residual |

**GEMV totals about 74%; kernel workload dominates.**

One prefill issues 750 launches in total: gemv q4k 336, rmsnorm 140, gemv q6k 64,
add/mul/silu 64, attention 64, rope 56, emb row 24, lm_head 1, argmax 1.

### Work per launch is extremely uneven

| Category | Launches | Ablation saving | Work per launch |
|---|---|---|---|
| rmsnorm | 140 | 2.6 ms | 18.6 us |
| gemv q4k | 336 | 51 ms | 152 us |
| gemv q6k | 64 | 15.6 ms | 244 us |

A 13× spread. **You cannot use one small kernel's ablation residual to solve the global fixed
cost.**

---

## 3. Bottleneck hypotheses already ruled out

| Hypothesis | Why it is ruled out |
|---|---|
| ALU instruction count | a probe removing 63% of the main-loop instructions (434→160, IMAD 211→1) made prefill 93.3→96.7 ms, i.e. 3.6% slower, consistent over 3/3 rounds |
| Tensor pipe | T=1 single 202 us vs T=8 single 301 us: 8× the multiply-adds cost only 1.5× the time |
| DRAM bandwidth | q4k effective 32.2 GB/s, q6k about 19–22 GB/s, lm_head 92.45 GB/s, ceiling about 97 GB/s |
| Occupancy 16→20 warps | block 256/288/320 three-point A/B is flat (256: 79/80/93, 288: 90, 320: 91/93 ms) |
| Occupancy 24 warps | PB=6 (110 ms) vs PB=8 (93.3 ms), but confounded by the batch count — neither confirmed nor refuted |
| digit table construction | ablation measures about 3% |
| Launch overhead | 64 q6k launches save 15.6 ms; if launches dominated the most it could be is 64×57 us ≈ 3.6 ms, measured 4.3× that |
| Hardware counter diagnosis | the BSP PMU only handles Falcon firmware/IRQ, there are no performance counters |

**GEMV kernels account for 74% but the bottleneck is still not located.**

### Retracted conclusions

1. "Locked by ALU issue" (from SASS 6.8 instructions/IMMA) — refuted by the probe measurement.
   A 63% instruction share is not a 63% time share.
2. "Prefill is launch-bound, L=57 us is 46%" — refuted by the q6k ablation. The mistake was
   attributing all 43 ms left after NOQ4 to launch overhead, when it contains the real work of
   414 non-GEMV kernels.

---

## 4. Directions not yet tested

**Access pattern.** lm_head runs at T=1 (no digit table, 8016 blocks, 92.45 GB/s) while the
multi-x kernels run at T=8 (619 prologue instructions per block building the table, 128 blocks,
32.2 GB/s).

To do: scan N from 2048 to 8192 with the same kernel and the same T, changing only N, and see
whether GB/s rises with the block count. If it does, 128 blocks cannot fill 8 SMs (2 resident per
SM = 16 slots, only 8 waves), and more parallelism is the lever.

### Known constraint pairs

Reducing the batch count is blocked by shared memory: BT = T·SEG·4·32·8 bytes. T=8/SEG=4 already
uses 32,768 B; T=24/SEG=4 would need 98 KB, above the 48 KB static limit. SEG=2 brings shared down
to 17,536 B, but registers stay at 100, blocks/SM is unchanged (still 2), and it adds barriers.

`__launch_bounds__` has two kinds of no-op: when shared memory is over budget the compiler does
not squeeze registers, and it may also fail to reach the target register count. Always compute the
resources before compiling and verify that REG actually moved.

---

## 5. Measurement method

### Ablation (reliable)

Null out the entry of one kernel category (timing only, output wrong) and measure the non-prof
end-to-end prefill difference.

Procedure:
1. Add the gate only in the GPU section (in the single-source `.cu` the SIM section comes first,
   so the first matching regex gates the wrong section)
2. **Positively confirm the variant's md5 differs from the baseline** (otherwise the gate landed
   in the wrong section and is a no-op)
3. Deploy under a file name the board has already cached (works around the NFS directory cache)
4. Non-prof end-to-end A/B, interleaved

### prof mode (not allowed for kernel-level comparison)

`--prof` synchronises on every launch; the measured overhead is about 170 us/launch, which swamps
the effect being measured. `--tokens 1` reads the pure-prefill GB/s.

### Key pitfalls

| Pitfall | Symptom | Criterion / fix |
|---|---|---|
| gate added to the SIM section | the variant's md5 is byte-identical to the baseline | positively confirm md5 ≠ baseline |
| stale NFS directory cache | `kuModuleLoad -> file not found` | overwrite a file name the board already cached |
| device allocation fails after a long run | both arms time out (including the stable BASE) | log shows `device alloc failed, rc=2` → reset the board |
| serial truncation | silent, only reports `not found` | set `tx_delay_us=20000` before every long command |
| de-duplication failure | both arms' numbers are digit-for-digit identical | use the timestamp of the `prompt tok` line, and require it to be later than this round's send time |
| leftover board-side exports | contaminates cross-round comparisons | explicitly export/unset in every round |

The same BASE configuration measured 94.0 ms on the long-running board and 81.3 ms after a reset,
a 14% difference. Ratios hold across boots; absolute values do not.

---

## 6. Current state

- Change set: 9 files / 1058 insertions / 20 deletions, **not committed**
- Default build md5 `f6a201907aca312f483d957fac0ef981`; all experiment scaffolding has been
  reverted
- bootfile `qcom8gen3`

Leftover artifacts (NFS / tmp, not in the repository):
`ops_noq4b.cubin`, `ops_noq6.cubin`, `ops_nonorm.cubin`, `ops_probe.real`;
`/tmp/orin_ablate2.py` (reusable by changing the cubin name), `/tmp/orin_prof1.py`

---

## 7. Open decisions

1. Whether to commit the change set
2. Whether to continue with the access-pattern scan above
