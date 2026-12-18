# SpacemiT K3 kuda step by step: build, boardless regression, board loading, operator/LLM benchmarks

> Language: **English** | [中文](k3-kuda-step-by-step.zh.md)

Board: SpacemiT K3 (`k3_com260_ifx`, 8× X100 scheduler cores + 8× A100 AI cores,
RVV 1.0 VLEN=1024 + IME2 + 8×384 KiB TCM), EwokOS. Flow:
**build → host QEMU boardless regression → fastboot board loading →
`k3_rvk_check` / `k3ai_bench` / `llm` benchmarks → compare against expected results**.
Sibling of the raspi5/q8b guides; the K3 difference is that **no GPU is involved**:
operators run on the A100 vector cores and the image is the RV64+RVV PIC
(`.rvk` / `.kfatbin`) produced by `kudacc --target spacemit.k3`, not a cubin or shader.

- Machine directory is `hardwares/spacemit/k3` (submodule). Status (README / wiki 28, 31):
  **brought up on hardware** — 16-core HMP, KUDA + kudacc-compiled CUDA on the A100
  cores, the `k3_rvk_check` operator suite board-verified
  (`K3_RVK_CHECK_ALL_PASSED`), and GGUF LLM inference running on the same compiled
  modules.
- The measured board-loading chain lives in
  [K3_HW_DEBUG_FLOW.md](../../hardwares/spacemit/k3/docs/K3_HW_DEBUG_FLOW.md)
  (2026-12-09/10: Linux blob reference, EwokOS up to a root shell §23, NVMe 800 MB/s
  §24). The blob layout and boot commands in §4 below are taken from its §7.2
  **measured** records.
- **On-board tests passed (2026-12-18)**: the `k3_rvk_check` operator suite is all
  OK on the board, and the LLM pp/tg throughput baselines are archived (§5.4:
  Qwen3-0.6B / Qwen3.5-2B, Q4_0); operator-level microbenchmark numbers (BENCH block
  GB/s / GFLOP/s) still await transcription from the board log — those table rows
  stay placeholders; never quote unmeasured numbers.
- Full correctness regression is possible without a board:
  `make -C projects/kudacc check-rv` runs the built-in operators plus 57 custom CUDA
  operators under QEMU at both VLEN=1024 (A100 profile) and VLEN=256 (X100 profile),
  including a `--strict-fp32` build and a generic `riscv64` build.

---

## 1. Prerequisites

| Item | Requirement |
|---|---|
| Cross toolchain | `riscv64-unknown-linux-gnu-gcc` (kernel and userspace); on PATH |
| Host compiler | `clang` 18+ (`kudacc-rv` compiles RV64GCV/Zvfh/IME2); `python3` (packing, pass checks) |
| Boardless regression (optional, recommended) | `qemu-riscv64` 8.2+ (`rva23s64,vlen=1024/256,zfh=true,zvfh=true`) |
| Board-loading chain | Type-C **peripheral** port (`dwc3@cad00000`; the Type-A port is host-only and cannot substitute) + host `fastboot`; serial 115200 8N1 (the measured link is a Pico UART+GPIO bridge, debug flow §1) |
| Network (optional) | On-board `sshd` + `nfsfsd` mount of a host directory; orders of magnitude faster than serial for `.kfatbin` and GGUF models |
| Model | Any llama-architecture GGUF; the 64 MiB initrd cannot hold large models (a 770M llama.gguf measurably overflows) — use NFS/NVMe |

## 2. Build

All commands run from the repo root (as in the QUICKSTART; the K3 `make.inc`
derives the root path itself).

```bash
# 1) Kernel: 16-core HMP + RVV context switch; image carries the RISC-V Image
#    header required by U-Boot booti
make -C hardwares/spacemit/k3/kernel
#    -> hardwares/spacemit/k3/kernel/kernel7.img / kernel7.elf

# 2) Userspace rootfs (includes libk3ai / libkuda / libkudabsp)
make -C hardwares/spacemit/k3/system

# 3) KUDA on-board check/benchmark programs + operator image
make -C hardwares/spacemit/k3/system/libs/kuda test
make -C hardwares/spacemit/k3/system/libs/kuda rvk
#    -> system/build_riscv/k3/rootfs/bin/{k3_rvk_check,k3ai_bench,k3_kuda_check,...}
#    -> system/build_riscv/k3/rootfs/lib/kuda/ops_rv.kfatbin

# 4) llm (the HW=k3 branch of its Makefile recurses into llm libs and the K3 BSP)
make -C projects/llm/bin/llm HW=k3 ARCH=riscv
#    -> projects/llm/bin/llm/build/llm (copy into the rootfs as /bin/llm)

# 5) Pack the ext3 rootfs (64M default; move large models out before packing)
hardwares/spacemit/k3/tools/pack_rootfs.sh
```

| Artifact | Location | Purpose |
|---|---|---|
| `kernel7.img` | `hardwares/spacemit/k3/kernel/` | U-Boot `booti` load (Image header, §4.1) |
| `rootfs.ext3` | `system/build_riscv/k3/` | initrd (64 MiB) |
| `ops_rv.kfatbin` | `system/build_riscv/k3/rootfs/lib/kuda/` | kudacc-compiled operator set (RVK ABI v5) |
| `k3_rvk_check` / `k3ai_bench` | same `rootfs/bin/` | operator error gates + microbenchmarks / libk3ai 1c-vs-Nc benchmark |
| `llm` | `projects/llm/bin/llm/build/llm` | GGUF inference and pp/tg benchmarks |

### 2.1 Rebuilding only the operator image (kudacc, host tool)

```bash
make -C projects/kudacc rv          # bin/kudacc + bin/kudacc-rv (must stay together)
./projects/kudacc/bin/kudacc --target spacemit.k3 \
    -o ops_rv.kfatbin projects/kuda/scripts/ops_all.cu
# custom operator set (second argument of k3_rvk_check)
./projects/kudacc/bin/kudacc --target spacemit.k3 \
    -o custom_rv.kfatbin projects/kudacc/tests/test_rv_custom.cu
# see which optimization passes fire per kernel, and why others fall back
./projects/kudacc/bin/kudacc --target spacemit.k3 --trace-passes -o t.kfatbin my.cu
```

`--target riscv64 --rvk` emits a vendor-extension-free generic RVV image (runs on
any RVV 1.0 chip or QEMU); `--strict-fp32` takes the exact-libm path. `kudacc` is a
**host** tool; there is no `kudacc` in the rootfs and there should not be one.

## 3. Boardless regression (host QEMU)

```bash
make -C projects/kudacc test check-passes   # frontend/scope/packing unit tests + pass-hit assertions
make -C projects/kudacc check-rv            # dual-VLEN numerical regression
```

What `check-rv` actually does (Makefile): compile `ops_all.cu` and
`test_rv_custom.cu` for the `spacemit.k3` profile, then run `verify_rv` under
`qemu-riscv64 -cpu rva23s64,vlen=1024` and `vlen=256` with per-operator parity;
plus a `--strict-fp32` build and a generic `riscv64` build.
**This proves numerical correctness of the compiled artifacts under RVV semantics,
not board-level performance**; board re-verification is `k3_rvk_check` in §5.1
(same images).

## 4. Board loading and boot

### 4.1 Kernel Image header and blob layout

This U-Boot (2022.10) `booti` only accepts the RISC-V Image header (magic2
`0x05435352`, non-zero `image_size`); the board-level
`kernel/bsp/k3_image_header.S` is already linked in. **The `go` command cannot be
used** (a0/a1 are not hartid/FDT). Three-segment blob layout (debug flow §7.2,
measured):

| Segment | blob offset | board address | Note |
|---|---|---|---|
| `kernel7.img` | `0x0` | `0x140000000` | U-Boot relocates to `0x104000000` |
| `rootfs.ext3` | `0x1000000` | `0x141000000` | 64 MiB, `addr:size` = `141000000:4000000` |
| `k3_com260_ifx.dtb` | `0x5000000` | `0x145000000` | must sit after the initrd |

### 4.2 Loading and boot commands

```text
# serial: within the 5s autoboot window after reset, send "s" repeatedly to
# interrupt (12 of them under the Pico soft-UART throttle)
i2c dev 6; i2c mw 0x4c 0x4c 0x17; fastboot usb 0
# host: fastboot stage blob 0x140000000; then send Ctrl-C on serial to release
# the fastboot loop
booti 140000000 141000000:4000000 145000000
```

Expected serial (measured example from 12-09, 8-core era; the current kernel is
16-core HMP):

```text
Moving Image from 0x140000000 to 0x104000000, end=1040bf000
[K3] early entry / [K3] fdt copied / [K3] mmu on
[K3] model=SpacemiT K3 Com260 IFX hart=0 fdt=0x3f7d53000
[K3] ram base=0x102000000 size=0x3fe000000 timebase=24000000 uart=0xd4017000
[K3] initrd=0x3f7d7b000..0x3fbd7b000 cores=8
[K3] rootfs source=initrd
...
login: root          # full standard-init chain (§23 measured); uname -a =
                     # Ewok micro-kernel OS, spacemit-k3, V 0.01
```

Verdict: an interactive root shell means loading succeeded. NVMe (PCIe port3,
Gen3 x1) is brought up: 16/64 MB streaming reads at **800 MB/s** (§24.5 measured);
`rootfs=nvme` is not wired yet, boot currently uses the initrd.

### 4.3 Network channel (images and models)

```sh
/bin/ipconfig
/bin/devcmd /dev/eth0 status
/bin/ipcserv /drivers/nfsfsd <MOUNT_DIR> <NFS_SERVER_IP>:<NFS_EXPORT>
/bin/bgrun /sbin/sshd <SSH_PORT>
```

From the host: `ssh -p <PORT> root@<BOARD_IP>`, `scp -O` for
`ops_rv.kfatbin` / `custom_rv.kfatbin` / GGUF. **After overwriting a same-named
large file over NFS the client may cache stale directory entries**: put updates in
a fresh subdirectory or remount (§6).

## 5. On-board verification and benchmarks

### 5.1 `k3_rvk_check`: operator error gates + 8×A100 microbenchmarks

```sh
/bin/k3_rvk_check /lib/kuda/ops_rv.kfatbin                     # built-in operator set
/bin/k3_rvk_check /lib/kuda/ops_rv.kfatbin /lib/kuda/custom_rv.kfatbin
K3_RVK_FAST_QUANT=0 /bin/k3_rvk_check ...                      # quantized ops compiled-only too
```

Error gates (source `k3_rvk_check.c`; each operator prints `OK/FAIL ... max_err=`):

| Operator | Shape / feature | Gate |
|---|---|---|
| `vec_add` | 4096, 16x64 | max_err < 1e-6 |
| `silu_mul` / `gemm`(NULL bias) / `rmsnorm` / `softmax` / `layernorm` | 1024~16x256, incl. shfl+barrier / SPMD | < 1e-5 |
| `gemv` | 37x128 warp-stride SPMD | < 1e-4 |
| `attention_decode_gqa` / `gqa3` | 8/2x64, switch+shfl_xor / SPMD | < 1e-5 |
| `argmax_f32` | 1024 threads | index bit-exact |
| `q4_0/q8_0/q6k/q4k_gemv` | several shapes | max_err + rel double gate |
| custom: `hist_u32` / `atomics_all`(17 kinds) / `warp_vote` | 8-core RV64A | bad == 0 |
| custom: `block_dot`(vfredusum) / `fp16_scale`(Zvfh) / `dyn_smem_rev` / `tiled_gemm_2d` / `axpby_silu` / `bits_and_half2` / `argmin_offset` / `warp_dot_bias` | — | 1e-6~1e-4 tiers |

Then a `--- BENCH (N iters, FORCE_COMPILED=...) ---` block with fixed shape:

```text
  BENCH vec_add(512K)                 :   x.xxx ms  (xx.xx GB/s)
  BENCH gemm(128x128x128)             :   x.xxx ms  (xx.xx GFLOP/s)
  BENCH gemv(256x2048)                :   x.xxx ms  (xx.xx GB/s, xx.xx GFLOP/s)
  BENCH attention_decode_gqa(32/8,256):   x.xxx ms  (xx.xx GFLOP/s)
  BENCH q4k_gemv  (1024x1024,g=8)     :   x.xxx ms  (xx.xx GB/s)
  ... (silu_mul/gelu/rmsnorm/layernorm/softmax/argmax/gqa3/custom same shape)
```

A full pass ends with **`K3_RVK_CHECK_ALL_PASSED`** — the single sign-off line for
board-level correctness.

### 5.2 `k3ai_bench`: libk3ai native 1c-vs-Nc and IME2 A/B

```sh
/bin/k3ai_bench 8 --a100 --ime2        # 8 threads, A100 domain, IME2 on
/bin/k3ai_bench 8 --a100 --no-ime2     # same load, IME2 off, for comparison
/bin/k3ai_bench 1 --x100               # X100-domain single-core reference
```

Two output sections: `=== 1. Numerical Self-Tests (RVV 1.0 + Zvfh) ===`
(`Self-tests: N passed, M failed`, M must be 0) and
`=== 2. Native EwokOS Performance (... 1c vs Nc ...) ===` (per line
`1c: ms (GB/s) | Nc: ms (GB/s) | x.xx x` scaling). Environment:
`K3_AI_CORES` / `K3_AI_MASK` (core-domain mask), `K3_IME2`.

### 5.3 `llm`: GGUF inference and pp/tg benchmarks

```sh
/bin/llm --gen <MODEL.gguf> --cubin /lib/kuda/ops_rv.kfatbin \
    --prompt "Explain RISC-V vector extension in two sentences." --tokens 64 --temp 0
/bin/llm --bench <MODEL.gguf> --cubin /lib/kuda/ops_rv.kfatbin --pp 128 --tg 64
/bin/llm --bench <MODEL.gguf> --cubin /lib/kuda/ops_rv.kfatbin --pp 10240 --tg 64  # long context
K3_KUDA_FORCE_COMPILED=1 /bin/llm --bench ...   # all operators on compiled artifacts
```

The EwokOS shell **does not strip single quotes**: use double quotes for a
`--prompt` containing spaces.

### 5.4 Expected results and baseline table

Correctness gates (**passed on the real board**): `k3_rvk_check` all OK with
`K3_RVK_CHECK_ALL_PASSED`; `k3ai_bench` self-tests 0 failed; `llm --gen` coherent
text.

LLM throughput baselines (**measured on board 2026-12-18**, provided by the project
side, board `k3_com260_ifx`):

| Model | Workload | prefill tok/s | decode tok/s |
|---|---|---|---|
| Qwen3-0.6B-Q4_0 | pp128/tg64 | 703.66 | 55.84 |
| Qwen3.5-2B-Q4_0 | pp128/tg64 | 378.75 | 19.15 |
| Qwen3.5-2B-Q4_0 | pp10240/tg64 | 383.16 | 17.47 |

Reading: long-context (pp10240) decode 17.47 vs short-context 19.15 is about -8.8%,
while prefill stays flat (383.16 vs 378.75). Re-measurement discipline: run each
item twice and keep agreeing values; record md5 of the image and llm as the
baseline fingerprint; update this table.

Operator-level microbenchmarks **[awaiting transcription from the board log]** —
BENCH block output shape in §5.1; fill after measuring:

| Item | Command | Baseline |
|---|---|---|
| `vec_add` 512K streaming | `k3_rvk_check` BENCH block | [pending] GB/s |
| `q4k_gemv` 1024x1024 | same | [pending] GB/s |
| `gemm` 128³ | same | [pending] GFLOP/s |
| IME2 gain | `k3ai_bench --ime2` vs `--no-ime2` | [pending] × |
| TCM gain | `K3_RVK_TCM=1` vs `=0`, rerun BENCH | [pending] × |
| 8-core scaling | the `x.xx x` column of `k3ai_bench 8` | [pending] × |
| compiled vs hand-written fast path | `K3_KUDA_FORCE_COMPILED=1` vs default | [pending] |

Cross-board reference (different models/quantizations — no direct cross-board
conclusions): 8gen3 Llama-3.2-1B Q4_K_M decode ~50.7 tok/s, raspi5 small synthetic
model ~23.4 tok/s; NVMe streaming 800 MB/s on this K3 board (§24.5). K3 DRAM peaks
around 51 GB/s (datasheet); measured streaming operators should land well below
that.

### 5.5 A/B knobs

| Knob | Default | Effect |
|---|---|---|
| `K3_KUDA_THREADS` | 8 | A100 worker threads (bound to harts 8..15) |
| `K3_KUDA_FORCE_COMPILED` | 0 | 1 = all operators on kudacc artifacts (`k3_rvk_check` sets it automatically) |
| `K3_RVK_FAST_QUANT` | 1 | 0 = quantized operators also purely on compiled RVK code |
| `K3_RVK_TCM` | 1 | 0 = disable TCM, fall back to DRAM (for A/B) |
| `K3_RVK_TILE_MAX_MB` | 256 | IME2 weight tile-cache quota (MiB) |
| `K3_AI_CORES` / `K3_AI_MASK` / `K3_IME2` | — | `k3ai_bench` core domain and IME2 switch |
| `--strict-fp32` / `--trace-passes` | — | compile time: exact libm / pass-hit diagnostics |

## 6. Troubleshooting

**Build / compile**
1. `kudacc` and `kudacc-rv` must sit together in `bin/` (the driver locates
   backends next to itself); looking for `kudacc` in the rootfs is a wrong turn —
   it is a host tool.
2. New image with an old `libkudabsp`: when ABI v5 `hw_caps` cannot probe IME2 the
   runtime **safely falls back to plain RVV** — no crash, but no IME2 gain either;
   before A/B, confirm BSP and image were built in the same batch (md5 parity).
3. A custom operator misses an optimization: read the rejection reasons via
   `--trace-passes` instead of guessing.

**Board loading / boot** (all pitfalls measured on real hardware; see the debug
flow sections cited)
4. `booti` magic error: kernel lacks the Image header (§4.1); `go` never works.
5. `fdt missing` falling back to QEMU defaults: the FDT buffer used to be 128 KiB
   while U-Boot hands over 162,500 bytes; now 256 KiB (§7.3).
6. Hang at boot with `cores=64`: `fdt_count_cpus` used to count cpu sub-nodes; now
   only `/cpus/cpu@N` itself counts and is clamped to `K3_HART_MAX` (§7.3).
7. **Reset pin dead after a panic**: GPIO reset pulses no longer reboot and Type-C
   does not enumerate — power-cycle is the only way out (§7.4). Make exception
   paths print to serial early; never park the board in a silent loop.
8. Single serial bytes lost: under the Pico soft-UART 20 ms/byte throttle, use 12
   "s" to interrupt autoboot and 5 `0x03` to release fastboot (§4 pitfall list).
9. UART suddenly stops transmitting: clearing `UUE(0x40)` in IER switches the UART
   unit off; the board code adds a 100 µs per-byte throttle (§10).
10. 64 MiB initrd cannot hold the model: move the 770M llama.gguf out before
    packing; models travel over NFS/NVMe (§24.4).

**Runtime**
11. Overwriting a same-named large file over NFS behaves like the old file: client
    directory-entry caching; use a fresh subdirectory or remount.
12. EwokOS shell does not strip single quotes: `--prompt '...'` keeps the quotes in
    the argument; use double quotes.
13. `llm` link missing the BSP: the `HW=k3` branch links `-lkudabsp -lk3ai`; make
    sure step 3 of §2 ran first.

## References

- [K3 QUICKSTART.md](../../hardwares/spacemit/k3/docs/QUICKSTART.md) — authoritative build/deploy/env entry
- [K3_HW_DEBUG_FLOW.md](../../hardwares/spacemit/k3/docs/K3_HW_DEBUG_FLOW.md) — loading chain and every real-board pitfall
- [wiki 28-kuda](../wiki/28-kuda.md) §K3 RVK path, [wiki 31-kudacc](../wiki/31-kudacc.md) §RV branch
- [kudacc README](../../projects/kudacc/README.md) — `check-rv` / contract verifier list
- Sibling benchmark guides: [raspi5](raspi5-kuda-step-by-step.md), [q8b](q8b-kuda-step-by-step.md), [orin-nano](orin-nano-step-by-step.md)