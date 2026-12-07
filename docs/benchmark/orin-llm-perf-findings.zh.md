# Orin Nano KUDA / LLM 推理性能优化：实测记录

> 语言: [English](orin-llm-perf-findings.md) | **中文**

日期：2026-12-06
平台：Orin Nano (GA10B, sm_87, 8 SM)，EwokOS
测试载体：Llama-3.2-1B-Instruct (Q4_K)，单次运行约 75 秒

本文只记录实测数据与由此得出的结论。推断部分单独标注。

---

## 一、已交付并验证的优化

批量多 x prefill GEMM 后的三模型全量复测，按每 token 归一。

| 模型 | 场景 | prompt tok | prefill tok/s | decode tok/s |
|---|---|---|---|---|
| Llama-3.2-1B | 散文生成 | 24 | 282 | 99.9 |
| | 重复句 | 26 | 292 | 100.0 |
| | 数数 | 21 | 226 | 100.5 |
| | 多轮对话 | — | — | 93.9 |
| Qwen3-4B | 散文生成 | 22 | 65 | 31.6 |
| | 重复句 | 24 | 87 | 31.5 |
| | 数数 | 20 | 81 | 31.5 |
| | 多轮对话 | — | — | 31.2 |
| Gemma4-E4B | 散文生成 | 22 | 48 | 21.1 |
| | 重复句 | 25 | 60 | 21.1 |
| | 数数 | 21 | 49 | 21.2 |
| | 多轮对话 | — | — | 20.6 |

### 场景定义

| 场景 | 实际 prompt（喂给模型的就是这个） | 参数 | 测什么 |
|---|---|---|---|
| 散文生成 | "Explain in one paragraph why the sky appears blue during the day." | `--ctx 512 --tokens 96` | 高熵自由文本 |
| 重复句 | "Repeat this sentence five times: The quick brown fox jumps over the lazy dog." | `--ctx 512 --tokens 64 --ignore-eos` | 低熵重复，强制生成满 64 token |
| 数数 | "Count from 1 to 30 separated by commas." | `--ctx 2048 --tokens 16` | 短生成、长上下文 |
| 多轮对话 | 6 轮对话（`@dialog.txt`） | `--dialog --ctx 1024 --tokens 96` | 长上下文累积后的 decode |

### 相对优化前的加速

prefill 绝对耗时降幅：Llama 197/212/174 → 85/89/93 ms（2.37×/2.41×/1.83×）；
Qwen 675/735/617 → 341/276/248 ms（1.97×/2.73×/2.49×）；
Gemma 830/1044 → 459/415 ms（1.91×/2.81×）。Decode Qwen 同启动 +5.4%。
全部输出文本正确。

### 归一后可见的规律

decode 三个场景几乎一致（Llama 99.9/100.0/100.5、Qwen 31.6/31.5/31.5、
Gemma 21.1/21.1/21.2）——每 token 读固定权重量，纯粹带宽受限，与内容无关。

prefill 随批次对齐波动大：Qwen 重复句 24 token = 3 个满批（8+8+8）得 87 tok/s，
散文生成 22 token = 8+8+6（末批只有 6 列）掉到 65 tok/s。末批不满是直接损失。

批量只换来 2–2.9× 而非 8×：T=8 理论上每 token 权重读取量应降到 1/8，
实际只快 2–2.9 倍，差出的部分是多 x GEMV 相对单列 GEMV 的带宽损失
（21.0 vs 69.4 GB/s）。

### 数据说明

- 多轮对话无 prefill 数值：驱动只报 decode 阶段，且三模型完成的轮数不同
  （Llama 到第 4 轮、Qwen/Gemma 只到第 1 轮），跨模型不可直接比。
- Gemma 三个场景各自独立复位测得（4.64 GiB 模型同启动二次加载会
  `device alloc failed`），故 Gemma 三行之间不构成同启动对照；
  Llama 和 Qwen 是同一启动内跑完的。
- 跨启动数字不可比（板漂移约 20%），只认同启动 A/B。

---

## 二、prefill 分项（消融法实测）

基准：Llama，24 prompt token，`LLM_PB=8`，复位后板子，79.3 ms。

| 成分 | 耗时 | 占比 | 依据 |
|---|---|---|---|
| gemv q4k | ~42.8 ms | 54% | 消融 51.0/94.0 ms（长跑板），按比例折算 |
| gemv q6k | 15.6 ms | 20% | 消融 BASE 79.3 → NOQ6 63.7 ms |
| rmsnorm | ~2.6 ms | 3% | 消融 BASE 81.3 → NONORM 78.7 ms，小于 BASE 离散 6.1% |
| 其余 | ~18.3 ms | 23% | 残差 |

**GEMV 合计约 74%，核工作量主导。**

一次 prefill 共 750 次发射：gemv q4k 336、rmsnorm 140、gemv q6k 64、
add/mul/silu 64、attention 64、rope 56、emb row 24、lm_head 1、argmax 1。

### 每次发射的工作量极不均匀

| 类别 | 发射数 | 消融节省 | 每次发射工作量 |
|---|---|---|---|
| rmsnorm | 140 | 2.6 ms | 18.6 us |
| gemv q4k | 336 | 51 ms | 152 us |
| gemv q6k | 64 | 15.6 ms | 244 us |

相差 13 倍。**不能拿单个小核的消融残差去解全局固定成本。**

---

## 三、已排除的瓶颈假设

| 假设 | 排除依据 |
|---|---|
| ALU 指令数 | 探针去掉主循环 63% 指令（434→160 条，IMAD 211→1），prefill 93.3→96.7 ms，慢 3.6%，3/3 轮一致 |
| 张量管线 | T=1 单次 202 us vs T=8 单次 301 us，8 倍乘加只多 1.5 倍时间 |
| DRAM 带宽 | q4k 有效 32.2 GB/s、q6k 约 19–22 GB/s，lm_head 92.45 GB/s，上限约 97 GB/s |
| 占用率 16→20 warps | block 256/288/320 三点 A/B 全平（256: 79/80/93，288: 90，320: 91/93 ms） |
| 占用率 24 warps | PB=6（110 ms）vs PB=8（93.3 ms），但受批次数混淆，未证实也未否证 |
| digit 表构建 | 消融测得约 3% |
| 发射开销 | q6k 64 次发射省 15.6 ms；若发射主导最多值 64×57 us ≈ 3.6 ms，实测 4.3 倍 |
| 硬件计数器诊断 | BSP 的 PMU 只做 Falcon 固件/IRQ，无性能计数器 |

**GEMV 核占 74% 但瓶颈仍未定位。**

### 已撤回的判断

1. "被 ALU 发射锁住"（据 SASS 6.8 指令/IMMA）——探针实测推翻。指令占比 63% 不等于时间占比 63%。
2. "prefill 发射受限，L=57 us 占 46%"——q6k 消融推翻。错误根源是把 NOQ4 剩余的 43 ms 全归给发射开销，其中含 414 个非 GEMV 核的真实工作量。

---

## 四、尚未检验的方向

**访问模式。** lm_head 是 T=1（无 digit 表、8016 blocks、92.45 GB/s），多 x 核是 T=8（每 block 619 条 prologue 建表、128 blocks、32.2 GB/s）。

待做：同核同 T、只改 N 的扫描，N 从 2048 到 8192，看 GB/s 是否随 blocks 数上升。若上升，说明 128 blocks 填不满 8 SM（每 SM 2 驻留 = 16 槽，仅 8 波），增加并行度即杠杆。

### 已知约束对

减少批次数被 shared 内存卡住：BT = T·SEG·4·32·8 字节。T=8/SEG=4 已占 32,768 B；T=24/SEG=4 需 98 KB，超 48 KB 静态上限。SEG=2 虽把 shared 降到 17,536 B，但寄存器仍 100，blocks/SM 不变（仍 2），且多屏障。

`__launch_bounds__` 有两种空操作：shared 超预算时编译器不压寄存器；或压不到目标寄存器数。必须先算资源再编，并验 REG 是否真动。

---

## 五、测量方法

### 消融法（可靠）

把某类核的入口置空（仅计时，输出错误），测非 prof 端到端 prefill 差值。

流程：
1. 只在 GPU 段加门（单源 `.cu` 里 SIM 段在前，首匹配正则会加错段）
2. **正向确认变体 md5 ≠ 基线**（否则门加错段＝空操作）
3. 部署到板端已缓存的文件名（绕开 NFS 目录缓存）
4. 非 prof 端到端 A/B，交错排列

### prof 模式（核级对照禁用）

`--prof` 每次发射都同步，开销实测约 170 us/launch，淹过待测效应。
`--tokens 1` 可读纯 prefill 的 GB/s。

### 关键坑

| 坑 | 表现 | 判据/解法 |
|---|---|---|
| 门加到 SIM 段 | 变体 md5 与基线逐字节相同 | 正向确认 md5 ≠ 基线 |
| NFS 目录缓存陈旧 | `kuModuleLoad -> file not found` | 覆盖板端已缓存的文件名 |
| 长跑后显存分配失败 | 两个臂同时超时（含稳定的 BASE） | 日志有 `device alloc failed, rc=2` → 复位板子 |
| 串口截断 | 静默，只报 `not found` | 每次发长命令前设 `tx_delay_us=20000` |
| 去重失效 | 两臂数字逐位相同 | 用 `prompt tok` 行时间戳，且须 > 本轮发送时刻 |
| 板端 export 残留 | 跨轮对比污染 | 每轮显式 export/unset |

同一 BASE 配置在长跑板 94.0 ms、复位后 81.3 ms，差 14%。比值跨启动有效，绝对值不可比。

---

## 六、当前状态

- 改动集：9 文件 / 1058 插入 / 20 删除，**未提交**
- 默认构建 md5 `f6a201907aca312f483d957fac0ef981`，全部实验脚手架已回退
- bootfile `qcom8gen3`

遗留产物（NFS / tmp，非仓库内）：
`ops_noq4b.cubin`、`ops_noq6.cubin`、`ops_nonorm.cubin`、`ops_probe.real`；
`/tmp/orin_ablate2.py`（换 cubin 名即可复用）、`/tmp/orin_prof1.py`

---

## 七、待决

1. 改动集是否提交
2. 上述访问模式扫描是否继续
