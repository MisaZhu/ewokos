# Apple M4 kuda 逐步指南：构建、部署、解码基准与预期结果

> 语言: [English](apple-m4-kuda-step-by-step.md) | **中文**

板卡：Apple M4（AGX G16G GPU），运行 EwokOS，经 UEFI → ANS2 NVMe ext3 根文件系统启动。流程为：
**构建 → scp 部署 → 正确性套件 → 合成模型 → ids 位精确门禁 → 基准测试 → 单 job 开销探针**。
坑点集中在第 7 章；主流程只讲怎么做。

- 机器目录是 `hardwares/apple/m4`。板卡移植本身（UEFI、NVMe、显示、RTKit）见 wiki 的 kudacc
  章节；本页覆盖 kuda/kudacc 计算栈。
- 第 5 章的数字来自 **2026-12-29/30 解码优化战役**的最终干净构建（所有战役诊断代码已剥离）：
  `ops.m4` md5 `57a3f33bd76bffb2b4f538112caf8c06`（70 个内核，915258 字节），`llm` md5
  `fca9d59b7fad53a5a6e1a6957297e280`。
-  headline：合成 llama 解码 **tg127 204.2–206.0 tok/s，对比战役基线 28.19 tok/s（7.2×）**，
  每一步优化的贪心 token ids 都位精确一致。

---

## 1. 前置条件

| 项目 | 要求 |
|---|---|
| 交叉工具链 | `aarch64-none-elf-*`（Arm GNU Toolchain，`brew install --cask gcc-aarch64-embedded`） |
| 主机工具 | `clang`/`clang++`（主机着色器编译器），`ccache` 可选 |
| 板卡 | EwokOS 已启动、`g2dd` 在运行、SSH 可达（`root`/`root`）；本战役使用 `10.91.9.112` |
| 仓库 | 完整检出，含 `hardwares/` 与 `projects/` 子模块；以下命令都在仓库根目录执行 |

Apple9 计算子集（M4 AGX 固件路径接受的指令范围）**没有共享内存、没有 warp shuffle、没有
barrier**；内核只能用 SSBO 指针、原子操作和 grid-stride 循环。本战役的所有 split 内核都是围绕
这一约束设计的。

---

## 2. 构建

### 2.1 M4 测试栈（ops.m4 / kuda_vec_add / kuda_jobcost / llm）

```bash
# 在仓库根目录；m4 的 makefile 通过 ewokos= 解析 SDK
make -C hardwares/apple/m4/system/libs/kuda \
     ARCH=aarch64 HW=macmini.m4 ewokos=$PWD MAKEINC_DIR=../../ all test jobcost
# -> "ops_all.m4k: 70 kernels (17 omitted), 915258 bytes"

# llm：必须按 gguf -> tok -> engine -> bin 顺序构建（每个库把头文件装进 SDK）
for d in gguf tok engine; do
    make -C projects/llm/libs/$d ARCH=aarch64 HW=macmini.m4 ewokos=$PWD
done
make -C projects/llm/bin/llm ARCH=aarch64 HW=macmini.m4 ewokos=$PWD
```

| 产物 | 生成位置（`system/build_aarch64/m4/rootfs/` 下） |
|---|---|
| `ops.m4` | `lib/kuda/ops.m4` |
| `kuda_vec_add` | `bin/kuda_vec_add` |
| `kuda_jobcost` | `bin/kuda_jobcost` |
| `llm` | `bin/llm` |

`ops.m4` 携带共享 ops 内核中的 **70/87 个**；17 个因需要 Apple9 子集之外的特性（共享内存 /
shuffle / barrier）而被省略。镜像加载进 `g2dd` 的 2 MiB 动态代码区，按内容哈希去重着色器。

### 2.2 优化镜像里有什么

所有 split 路径对 AGX **默认开启**（按设备名门控），并提供逐特性环境变量退出开关（第 6 章）：

- `q4k_gemv_sk` / `q6k_gemv_sk` + `gemv_sk_red`：split-K GEMV，每行 S=2..8 个部分和，每组一次
  串行归约内核（归约顺序固定，因此部分和求和位精确）。
- `rmsnorm_ss` / `rmsnorm_inv` / `rmsnorm_apply`：分块平方和 rmsnorm。
- `gqa_scores` / `gqa_sm_max` / `gqa_sm_exp` / `gqa_sm_sum` / `gqa_sm_apply` / `gqa_out`：分组
  注意力，内含位精确的 split softmax（并行 exp 预计算 + 按 p 升序串行求和）。
- 残差加改走 `vec_add` + split rmsnorm，替代串行 thread-0 的 `add_rmsnorm` 内核体（split-K
  之后最大的单项收益，见 5.2）。
- 分片 argmax（`LLM_ARGMAX_PARTS`）。

---

## 3. 部署到板卡

```bash
R=system/build_aarch64/m4/rootfs
scp $R/lib/kuda/ops.m4   root@10.91.9.112:/tmp/ops_opt5.m4
scp $R/bin/kuda_vec_add  root@10.91.9.112:/tmp/kuda_vec_add
scp $R/bin/kuda_jobcost  root@10.91.9.112:/tmp/kuda_jobcost
scp $R/bin/llm           root@10.91.9.112:/tmp/llm_final
```

然后在板卡上（nsh）：

```sh
chmod 755 /tmp/kuda_vec_add /tmp/kuda_jobcost /tmp/llm_final
md5 /tmp/ops_opt5.m4 /tmp/llm_final     # 任何测量之前必须与主机 md5 一致
```

- **nsh 里 `chmod +x` 是静默空操作** —— 文件权限仍是 `----------`，执行报 "inexecutable!"。
  一律用 `chmod 755`。
- 本镜像的 `/tmp` 跨重启持久（已验证），但仍按临时区对待：重启后先重新校验 md5 再信任二进制。

---

## 4. 运行

### 4.1 正确性套件

```sh
/tmp/kuda_vec_add /tmp/ops_opt5.m4
```

健康输出以 `APPLE M4 AGX KUDA vec_add PASS` 结尾；设备行为 `Apple M4 GPU (AGX G16G)`。

### 4.2 合成模型 + ids 位精确门禁

```sh
/tmp/llm_final --synth /tmp/small.gguf E=1024 L=4 KV=4 HD=64 FF=4096 V=4096 CTX=256
/tmp/llm_final --gen-ids /tmp/small.gguf 100,120,140,160,180,200,220,227 96 --cubin /tmp/ops_opt5.m4
```

`--gen-ids` 打印包含全部 96 个贪心输出 id 的 `ids:` 行。**每一步优化的门禁：基线与优化二进制的
`ids:` 行必须逐字节一致**（参考序列见 5.1）。`CTX=256` 保证 `pp128+tg128` 不超出训练 ctx。

### 4.3 基准测试

```sh
/tmp/llm_final --bench /tmp/small.gguf --pp 128 --tg 128 --cubin /tmp/ops_opt5.m4
```

背靠背跑两遍；tg 两次之间应在 ~1% 以内。headline 数字**不要**加 `--prof`（见 7.4）。

### 4.4 单 job 开销探针

```sh
/tmp/kuda_jobcost /tmp/ops_opt5.m4
```

打印 usleep 唤醒开销、平凡 job 的批量扫描（边际单 job 链路开销 + 单次提交往返截距）、1M 元素
流式扫描，以及 5.4 使用的解码形状逐内核边际开销。

### 4.5 A/B 开关

nsh 会丢弃 `VAR=x cmd` 前缀 —— 用 `export` 设置变量：

```sh
export LLM_GEMV_SPLIT=0; /tmp/llm_final --bench /tmp/small.gguf --pp 128 --tg 128 --cubin /tmp/ops_opt5.m4
export LLM_GEMV_SPLIT=1
```

整个战役使用的 ABBA 纪律：同一次启动内按 A(基线) B(优化) B(优化) A(基线) 顺序测量，漂移就无法
伪装成收益。

---

## 5. 预期结果（2026-12-29/30 实测，最终干净构建）

### 5.1 正确性

- `kuda_vec_add`：全套 **PASS**（`APPLE M4 AGX KUDA vec_add PASS`）。
- `--gen-ids` 参考 ids（战役中每个构建都一致，基线 → 最终）：

```
ids: 342 3977 3977 3977 3977 3977 3977 3977 3977 3977 1019 3977 3977 3977 3977 3977 3977 1019 3977 1019 1019 3977 1019 3977 1019 3977 3977 3977 1019 3977 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 684 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 3977 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 1019 3977 1019 1019 1019 1019 1019 684 1019 4066 1019 684 1019 1019 684 1019 1019 4066 4066 4066 4066 4066
```

- 最终构建：`genids: rc=0 prompt=8 out=96`，解码 **224.18 tok/s**，内核启动 **12778 次 / 104
  token（122.9 次/token，含 prefill）** —— 与带诊断插桩的构建启动次数完全相同，证明清理没有
  改变任何 dispatch 行为。

### 5.2 战役阶梯（ABBA 验证，每一步 ids 位精确）

| 步骤 | tg127 tok/s | 证据 |
|---|---|---|
| 战役基线（串行 GEMV、融合内核体） | **28.19** | split-K ABBA 的 A 侧 |
| + split-K q4k/q6k GEMV + 串行部分和归约 | **98.58**（+250%） | ABBA 28.19 → 98.58 |
| + split rmsnorm + 分片 argmax | ~112.5 | add-rms ABBA 的 A 侧 |
| + 残差加走 vec_add + split norm（替代串行 thread-0 `add_rmsnorm`） | **190.20**（+69%） | ABBA 112.55 → 190.20；关掉开关复现 112.99 |
| + 位精确 split softmax | **204.45**（+1.9%） | ABBA 200.59 → 204.45 |
| 最终干净构建（诊断剥离） | **204.18 / 205.96** | 背靠背两次 bench |

最终干净构建两次运行：**pp128 218.17 / 215.78 tok/s**，**tg127 204.18 / 205.96 tok/s**。

串行 `add_rmsnorm` 的教训：内核总和与单 token 时间之间 ~3.2 ms 的缺口藏在一个 thread-0 串行
归约里，批量内核扫描把它误归为"开销"。在相信任何 roofline 之前，先闭合内核总和与端到端的缺口。

### 5.3 流式带宽墙 vs GEMV（roofline）

- `vec_add` 8 MiB × 3 缓冲的流式带宽墙：多次运行 **35.3 / 47.7 / 53.9 GB/s**。
- split-K GEMV 权重流量：**~15–17 GB/s**。
- 剩余 ~2–3× 差距是 **Apple9 子集的结构性限制**：没有共享内存和 shuffle，只能每线程标量累加 +
  全局原子部分和。可能缩小差距的两个杠杆都已实测并证伪（5.5）。在子集内这已是实际最优；真实
  1B 模型解码等待捐赠板卡（参考：Strix Halo 在 Llama-3.2-1B Q4_K_M 上实测 247.3 tok/s）。

### 5.4 解码形状逐内核边际开销（`kuda_jobcost`，批量）

| 内核（形状） | µs/次 |
|---|---|
| q4k gate/up GEMV（N=4096, K=1024, S=4） | 137.5–154 |
| q4k down GEMV（N=1024, K=4096, S=8） | 157–161 |
| q6k up GEMV（N=4096） | 203–207 |
| q proj GEMV（N=1024, K=1024, S=4） | 52–59 |
| `gemv_sk_red` | 5.8 |
| `rmsnorm_ss` / `_inv` / `_apply` | 10.6 / 12.6 / 5.8 |
| gqa scores / softmax / out | 24.3 / 70.9 / 46.5 |
| 分片 argmax | 5.7 |

批量 Work 内的边际单 job dispatch 开销：**~6.3 µs/job**；单次提交同步往返新态 ~322 µs（7.4）。
GEMV 占单 token 时间的 ~80%。

### 5.5 实测后否决的杠杆（没有新证据不要重试）

| 杠杆 | 结果 | 结论 |
|---|---|---|
| `sk64` 更细 split-K 分块（更多线程） | 真实 FF=4096 形状下中性（165 vs 158 µs）；K=2816 探针"收益"是末块余数不均衡 | 回退，md5 与基线一致 |
| `q4k_gemv_sk_mr` 交错双行（x 复用） | qproj 94.8 vs 58.4 µs，down 170.7 vs 159.0，gate 179.5 vs 137.7；每线程溢出 16 B | 回退 |
| `q4k_gemv_sk_mr2` 顺序双行（无溢出，x 驻 L1） | qproj 102.8 vs 58.4 µs，down 203.6 vs 159.0，gate 219.2 vs 137.7 | 回退；证伪 x 流量假设 —— GEMV 受线程数/延迟隐藏限制 |
| `LLM_SPEC=1` prompt-lookup 投机解码 | 本工作负载 0 次起草（生成 ids 从不重复 prompt n-gram） | 中性，仅保留 opt-in |

两次回退都以字节一致证明：`ops.m4` md5 回到 `57a3f33b…`，`kuda_jobcost` 回到 `132a2bb2…`。

---

## 6. 环境变量开关（AGX 全部默认开启；`0` = 退出）

| 变量 | 控制 |
|---|---|
| `LLM_GEMV_SPLIT` | split-K q4k/q6k GEMV + 部分和归约 |
| `LLM_RMS_SPLIT` | 分块平方和 rmsnorm |
| `LLM_ADD_RMS_SPLIT` | 残差加走 vec_add + split norm（默认 1） |
| `LLM_GQA_SPLIT` | 分组无共享内存注意力拆分 |
| `LLM_GQA_SM_SPLIT` | gqa 内的位精确 split softmax |
| `LLM_ARGMAX_PARTS` | 分片 argmax 偏好 |
| `LLM_SPEC` | opt-in prompt-lookup 投机解码（此处中性） |
| `LLM_GEMM_SK` | split-K 多 x prefill GEMV（§9；AGX 默认开启） |
| `LLM_GEMM_MX` | 朴素权重复用多 x GEMV（§9；已证明回退，仅作 sk 关闭时的兜底） |
| `LLM_GQA_ROWS_SPLIT` | 批处理因果 prefill 注意力行（§9；AGX 默认开启） |

关掉任何一个都必须复现对应基线吞吐**且** ids 一致 —— 这就是 ABBA 门禁。

---

## 7. 坑点

1. **nsh 特性**：`chmod +x` 静默空操作（用 `chmod 755`）；没有 `tail`（用 `grep`/`head`）；
   `VAR=x cmd` 前缀被丢弃（用 `export VAR=x; cmd`）；双引号 ssh 命令串里的单引号会被搅乱 ——
   改为上传脚本。
2. **每次部署、每次重启后都要过 md5 门禁。** 设备 shell 和 sshd 曾静默吞掉二进制替换；一个
   陈旧二进制会作废整个测量会话。
3. **探针形状会撒谎。** sk64 的"收益"只存在于 K=2816（nb=11, S=8 → 末块不均衡）；在部署的
   FF=4096 形状下是中性的。务必在真实形状复测。
4. **`--prof` / 逐次同步会扭曲单 job 状态。** 新态单 job Work 同步往返 ~322 µs，但在逐次同步
   探针态会退化到 ~3 ms；批量解码不受影响。不要把 `--prof` 数字当 headline 吞吐引用。
5. **潜在掉板**：套件里 `perf_copy_latency` 的 4 MiB 路径在部分启动中触发过非确定性掉板
   （ssh exit 255）。掉板后停止设备操作、重启、重新校验 md5 再继续 —— `/tmp` 产物会保留。
6. **`llm` 需要显式 `--cubin`** 指向部署的镜像；默认 `ops.cubin` 按相对路径解析会加载失败。
7. **`--bench` 会把 ctx 钳制到模型训练 ctx**：合成时用 `CTX=256` 才能容纳 `pp128+tg128`；
   省略 `--ctx` 时自动取 `pp+tg+64`。
8. **运行中的 3D 应用会把解码吞吐砍半。** 当 GUI 合成器加一个 Vulkan 应用（`towerbuilder`）
   存活时，*已知良好* 的 `llm_final`+`ops_opt5.m4` 基线测得 tg127 **91.9** 而非 204。关闭该 3D
   应用后同一分钟即恢复 204.25。信任任何数字前先 `ps` 查 GPU 竞争者并（经用户同意后）关闭；
   基线偏低在未被证明否则之前一律视为环境竞争。

---

## 8. 编译器代码生成增益至 ~297 tok/s；宽加载与 shuffle 杠杆关闭（2026-12-30）

### 8.1 当前已验证吞吐（增益定位到镜像）

用当前 `agxcompiler` 重建规范镜像
（`make -C hardwares/apple/m4/system/libs/kuda ARCH=aarch64 HW=macmini.m4 … all`）及 m4 `llm`：

| 产物 | md5 | 大小 | kernel 数 |
|---|---|---|---|
| 新 `ops.m4` | `704df4ea874e4ba02263fc6dbdded4a9` | 735786 B | 71 |
| 新 `llm` | `a88782b54c88fe5a4b06b17bca0f0c77` | 753576 B | — |
| 旧 `ops_opt5.m4` | `57a3f33b…` | 915298 B | 70 |
| 旧 `llm_final` | `fca9d59b…` | 753104 B | — |

静板 ABBA（新镜像+二进制，`--pp 128 --tg 128`，各两次）：

| 门禁 | tg127 tok/s | pp128 tok/s |
|---|---|---|
| `LLM_GEMV_W=0`（默认） | 296.71 / 297.55 | 303.50 / 302.88 |
| `LLM_GEMV_W=1`（`sk_w`） | 293.86 / 295.03 | 302.23 / 302.46 |

归因（同一静板，`LLM_GEMV_W=0`）：

| 二进制 × 镜像 | tg127 | pp128 |
|---|---|---|
| 旧 `llm_final` × 旧 `ops_opt5`（参考） | 204.25 | 217.74 |
| 新 `llm` × 旧 `ops_opt5` | 205.64 | 216.83 |
| 旧 `llm_final` × 新 `ops.m4` | 295.85 | 304.36 |

**+45% 增益完全来自镜像**（编译器代码生成）：新镜像更*小*（735786 对 915298 B）却快约 1.45×，
llm 二进制基本中性。正确性：gate-off 与 `sk_w` gate-on 的贪心 `ids:` 行均与参考**逐位一致**，
launch 数同为 **12778**，`kuda_vec_add /tmp/ops_e2e.m4` 以 `APPLE M4 AGX KUDA vec_add PASS`
结束且 **0 FAIL**。headline：合成 llama 解码 **tg127 ~297 / pp128 ~303 tok/s**（28.19 战役基线的 10.5×）。

### 8.2 宽加载 split-K `q4k_gemv_sk_w` —— 真实形状下中性

`LLM_GEMV_W=1` 把 q4k 解码路由到 128 位加载孪生体 `q4k_gemv_sk_w`。在部署的合成形状（FF=4096）
下比标量 `q4k_gemv_sk` **慢约 1%**（tg 均值 294.4 对 297.1），ids 逐位一致。这印证了 roofline
结论（5.3）：GEMV 受线程级延迟隐藏限制，而非加载宽度限制——更宽的加载推动不了真实形状解码。
该 kernel 保持**默认关闭**（`LLM_GEMV_W=0`），作为可选探针保留，而非上线加速。

### 8.3 SIMD shuffle —— 寄存器缓存阻塞点已证实，默认门禁关闭

Apple9 引擎带有 `{window}shuffle*` 编码（`AGX_APPLE9_ENC_SHUFFLE`，xor/up/down），但 G16/M4 上的
lane 图案探针证实交换指令从寄存器**缓存**而非寄存器堆读源：load 喂入的源读 0（空缓存行），
ALU 喂入的源读先前 kernel 的陈旧斜坡，且 src hint 不在寄存器堆与缓存间选择（hint 1==2==3 返回
逐字节相同的陈旧内容）。tiny 引擎的 compact-ALU/自编 load 生产者从不写该缓存。曾构建、字节级
验证并上板测试 full-form bitop IOR 置 `dst.cache=1`（完整驱动的 `agx_opt_register_cache` 桥接）
——在本硬件上**未能**修复，已回滚。shuffle 保持默认门禁关闭（`KUDACC_M4_SHUFFLE`，默认 off；
`subset_skip` 拒绝依旧）。门禁关闭时，无论编码是否存在 `ops.m4` 都逐字节一致（md5 `704df4ea…`），
故上线路径不受影响。关闭此差距需要一条可用的寄存器缓存发布路径，而非 kernel 调优。

### 8.4 真实解码形状下的 roofline（新编译器，`kuda_jobcost`）

`kuda_jobcost /tmp/ops_e2e.m4`（md5 `b5466c2a…`），批量 N=128，S=8，每形状 ABBA；权重流量
`nr*(kk/256)*144` 字节：

| Llama-3.2-1B 形状 | `sk` GB/s | `sk_w` GB/s |
|---|---|---|
| q/o 2048×2048 | 28.7 | 28.7 |
| k/v 512×2048 | 18.5 | 18.5（受 launch 限制） |
| gate/up 8192×2048 | 32.3–32.5 | 32.6–32.7 |
| down 2048×8192 | 33.3 | 33.3 |

安全流式墙 `vec_add` 4MB×3（有效 `now_ms` 计时，非套件的量化 perf 计时器）：
**72.2 GB/s**（174.3 µs/launch）。`q4k_gemv_sk_ws` 在门禁关闭镜像中缺失（跳过）。

解读：真实形状下行数更大，线程数比小合成模型多 4×+，故标量 split-K 已能隐藏加载延迟并达到
**28–33 GB/s**；宽加载增益 ≤0.5%（用新编译器再次印证 8.2）。相对 4MB×3 墙（~72 GB/s；历史
8MB×3 DRAM 墙为 35–54 GB/s，故 4MB 数字部分受缓存助力）约有 **2× 结构性余量**，且它位于
归约/原子结构——即被阻塞的 shuffle/smem 子集杠杆之后，而非加载宽度。~297 tg 合成是子集内
实际最优；剩余差距是编译器子集工作，而非 kernel 调优。
---

## 9. Prefill 战役：pp≈tg 根因与 +50% 修复（2026-12-30）

用户报告："prefill 速度应该远高于 tg"，但实测 pp128 ≈ tg127 ≈ 300。

### 9.1 根因（已证明，两层）

1. **Apple9 镜像里没有任何批处理 prefill kernel。** 无 smem/无 shuffle 子集省略了全部
   `gemm`/`gemvc*`/`prefill_rows`，于是 `w_gemvN` 与 `k_gqa_rows` 回退到逐 token 串行
   发射 —— prefill 在构造上就等于 decode。
2. **普通 llama `forward_batch` 根本没调用 `w_gemvN`**：每个投影都在逐 token 循环
   `w_gemv`。已把 q/k/v/o/gate/up/down/head 改走 `w_gemvN`（selftest 1582/0，批处理
   门禁全关时吞吐中性）。

途中关闭的干扰项：p48/p64 "崩溃"是内核 exec 命令行上限（`PROC_INFO_MAX_CMD_LEN` = 256）
导致 `exec` 静默失败 —— 不是 GPU bug。已用 libc `E2BIG` 守卫 + shell exec 报错修复；超长
spec 必须走脚本文件（`/tmp/shell_fix /tmp/script.sh`）。

### 9.2 什么回退了、什么有效

- **朴素权重复用 mx**（`q4k_gemm_mx`，每线程 1 行 × 4 token）：pp 275 < 302，回退。
  标量整行点积是延迟受限（~1.35 GB/s），4× 权重复用补不回来。仅保留为兜底
  （`LLM_GEMM_MX`，被 sk 遮蔽）。
- **Split-K 多 x**（`q4k_gemm_sk`/`q6k_gemm_sk` + `gemm_sk_red`）：每线程
  (行, K 分块, 4-token 瓦片) —— decode 级 K 并行 + 权重摊销。安静板 ABBA：
  pp128 302.7/302.3 → 404.1/411.0（**+35%**），tg 中性，ids 位精确。门禁
  `LLM_GEMM_SK`（AGX 默认开）。必须以 `!q4_packed` 为门禁（gemvr 重排布局）。
- **批处理因果注意力行**（`attention_gqa_rows_{scores,sm_max,sm_exp,sm_sum,sm_apply,out}`）：
  六个无 smem grid-stride 阶段，镜像 decode split 三件套并保持每行相同 FP 顺序
  （d 升序点积、p 升序 max/exp/sum/apply/out）—— 每行与其串行 decode 发射位精确一致，
  但 T 行共享每阶段一次发射。第 t 行注意 plen+t 个 KV 项；scratch 按 1M float（4 MiB）
  预算分批。门禁 `LLM_GQA_ROWS_SPLIT`（AGX 默认开）。存在 sk/mx kernel 时 prefill
  分块上限 8 → 32（受 16M float（64 MiB）sk 部分和预算钳制）。

### 9.3 最终安静板 ABBA（基线 `llm_e2e`+`ops_e2e.m4` 对 `llm_rows`+`ops_rows.m4`）

| 运行 | pp128 tok/s | tg126 tok/s |
|---|---|---|
| A1 基线 | 299.99 | 295.32 |
| B1 rows+sk | **453.55** | 295.20 |
| B2 rows+sk | **451.02** | 294.06 |
| A2 基线 | 302.94 | 294.15 |

**pp +50%**（均值 301.5 → 452.3），tg 中性。正确性：genids 对基线位精确 ——
p16（spec 100..115，16 出）ids `1019 3977 …`，p64（spec 0..63，8 出）ids `681 342 3977 …`；
发射数 p16 3285 → 2146，p64 6271 → **1277**（少 4.9×）；genids prefill p16 233 → 413、
p64 292 → 426 tok/s。产物：`/tmp/llm_rows` md5 `5143ac0bfd4cec63ff92775d82bd0127`，
`/tmp/ops_rows.m4` md5 `d904c0b5f3c1053cd64fa3506b1c91ac`（82 kernel，+6 行阶段）。

### 9.4 剖面变化（`--prof` pp128；同步扭曲绝对值，占比才是信号）

| 类别 | 之前（sk 镜像） | 之后（rows 镜像） |
|---|---|---|
| attention | 3072 次，1153.6 ms，**56.1%** | 120 次，52.4 ms，**10.0%** |
| gemv q4k | 424.7 ms，20.6% | 247.3 ms，47.3% |
| gemv q6k | 176.2 ms，8.6% | 88.6 ms，17.0% |
| emb row | 67.1 ms，3.3%（128 次串行发射） | 66.6 ms，12.7%（仍串行） |
| kernel 总时间 | 2060 ms | 522.6 ms |

剩余 pp 锚点（按大小）：sk GEMV 每 T-token 分块读权重 ceil(T/4) 次（TT=4 时 4× 摊销；
更大 token 瓦片需要更多具名标量累加器 —— Apple9 拒绝局部数组）；以及 128 次串行
`emb row` 发射（批处理 gather 可去掉约 12% 剖面时间）。pp/tg 现为 1.53×；在这个 4 层
合成模型上，逐行 norm/rope 与发射地板把现实上限压在 ~2× tg 附近 —— 真实模型的批处理
矩阵更大，自然呈现 pp≫tg。

仿真注记：`LLM_GQA_ROWS_SPLIT=1` 时主机 selftest 有 9 个仅容差级 pair==incr 差异
（≤6.1e-5），因为仿真 decode 走 `gqa3` 蝶形孪生而 rows kernel 保持升序；设备镜像省略
`gqa3`，故设备 decode 与 rows 位精确一致（独立探针：0/512 位不匹配）。全部 greedy/token
检查通过。


---

## 10. 真实 Llama-3.2-1B 上板与 GPU VA 窗口冲突修复（2026-12-30）

真实模型：Llama-3.2-1B-Instruct Q4_K_M（设备侧 0.75 GiB，16 层，embd 2048，FF 8192，
vocab 128256，Q6_K/Q4_K 混合）。前面的合成模型门禁位精确，但真实模型最初生成 `!`/乱码，
并间歇出现层内 NaN 和 `1e9` 量级 logits。

### 10.1 根因：kllm GPU VA 基址与 AGX 2D alias 窗口重叠

- `kuda` 把设备分配映射到 `M4_GPU_VA_BASE = 0x4000000000+`。
- AGX 2D 缓冲别名周时也使用 `AGX_ALIAS_BASE = 0x4000000000`（DST/SRC/TMP 变体占用
  `0x4000000000..0x40c0000000`，每个变体 64 MiB）。
- 桌面/合成器把 2D 缓冲重映射到某个 alias 变体时，其 PTE 更新会静默覆盖同 VA 的 kllm
  权重/激活 PTE（`agx_kllm_map` 只校验对齐与范围，不检查窗口交叉）。
- 典型症状：`d12` 出现 134 个 NaN 或随机层损坏，输出头（位于 bump 窗口起始处的
  `token_embd`）把 2D 缓冲字节当 Q6_K 权重读出，产生 `1e9` 级 logits。小合成模型容量
  小于第一个 64 MiB alias 变体，因此此前合成门禁一直通过。

### 10.2 修复：GPU VA 窗口互不重叠

| 窗口 | 用途 |
|---|---|
| `0x3000000000..` | AGX 固定 2D/compute 槽（DST/SRC/TMP/VOUT/.../PARAMS） |
| `0x4000000000..0x40c0000000` | AGX 2D alias 变体（DST/SRC/TMP） |
| `0x5000000000..` | `bsp_m4_kllm` 固定角色槽（Vulkan/CL） |
| `0x6000000000..` | `kuda` kllm 设备映射 bump 窗口（**原 `0x4000000000`**） |
| `0x8000000000..` | `projects/kllm` M4 arena（**原 `0x4000000000`**） |
| `0x10000000000..` | AGX 代码区（低于 42-bit UAT 上限） |

改动文件：`hardwares/apple/m4/system/libs/kuda/src/backend.c`（`M4_GPU_VA_BASE`）、
`projects/kllm/src/backend/cpu_backend.cpp`（`KLLM_M4_ARENA_VA`）。

### 10.3 验证（修复后二进制，板端 `10.91.9.68`）

- **单 token BOS 与 `spark01` `llama-eval-callback` 对拍**（同一 GGUF）：
  - `embd sum`：M4 `0.9484657` vs 参考 `0.948465`
  - `ffn_out-0 sum`：M4 `38.56914` vs 参考 `38.5802`
  - `result_norm sum`：M4 `-64.731` vs 参考 `-64.394`
  - `result_output` 前三个值：M4 `2.15485 / 2.78974 / 6.55613` vs 参考 `2.1410 / 2.7942 / 6.5551`
  - 差异仅来自浮点累加顺序；无 NaN、无 `1e9` 级 logits。
- **贪心正确性**：
  - `The capital of France is`（16 token）：` Paris. The capital of France is Paris. The capital of France is Paris.`（重复运行一致）
  - `1+1=`（8 token）：`2` / `2+2=4`
  - BOS 单 token 贪心 id 稳定为 `16309`。
- **性能（真实 1B 模型）**：

| 运行 | load | prefill | decode |
|---|---:|---:|---:|
| pp64 / tg31 | 2566.3 ms | 1676.6 ms（38.17 tok/s） | 960.9 ms（32.26 tok/s） |
| pp128 / tg63 run1 | 2564.7 ms | 3347.7 ms（38.24 tok/s） | 2001.8 ms（31.47 tok/s） |
| pp128 / tg63 run2 | 2039.1 ms | 3330.5 ms（38.43 tok/s） | 1991.8 ms（31.63 tok/s） |

约 0.75 GiB 权重/token 下 32 tok/s 对应约 24 GB/s 有效带宽。部署产物：
`ops.m4` md5 `704df4ea874e4ba02263fc6dbdded4a9`，修复版 `llm` md5
`8c6cac477220a5bcc1b039926699523d`（已复制到板端 `/bin/llm` 与 `/home/root/llm`）。
