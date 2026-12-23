# EwokOS 在 A210 上使用 TORQ-Tile

本指南介绍如何在知合 A210 的玄铁 CPU 上构建和验证 EwokOS 的 RVV 1.0 推理路径。先启动带自检的小镜像，再用 Qwen3-0.6B Q4_K_M 做 256+1 基准，或用 Llama-3.2-1B-Instruct Q4_K_M 做对话基准。

## 从模型到 CPU

```mermaid
flowchart TD
    GGUF["Qwen3 / Llama · Q4_K_M GGUF"] --> LLM["a210-rvv-bench / libllm"]
    LLM -->|"提交算子与参数"| KUDA["KUDA · kuLaunchKernel"]
    KUDA --> TORQ["A210 TORQ 后端"]
    Module["llama-torq-tile.torq"] -.-> TORQ
    TORQ -->|"加载时调用 k3_prepack"| Packed["原地重排 Q4_K / Q6_K 权重"]
    Packed -->|"按矩阵缓存 Q4_K 和 Q6_K 的 FP32 缩放参数"| Quant["TORQ-Tile 整数微内核"]
    TORQ -->|"预填充 GEMM，每批最多 8 个 token"| Panel["共享权重和 scale · Q4_K 最多 8 行，Q6_K 最多 4 行"]
    Panel --> Quant
    TORQ -->|"单 token GEMV · Q4_K / Q6_K 分位累加"| Quant
    TORQ -->|"FP32 GEMV、加法、乘法、SiLU"| Float["TORQ-Tile FP32 微内核"]
    TORQ -->|"预填充 attention_prefill_gqa_rows"| GQA["按 KV 头分组，每组最多 16 个查询"]
    GQA --> K["K 分块转置 · 按历史位置并行计算 QK"]
    K --> SM["因果边界与 TORQ-Tile RVV softmax"]
    TORQ -->|"写入 KV 时更新对应的 V 行"| View["V 连续缓存 · 按头、位置、特征排列"]
    View --> V
    SM --> V["按头读取 V 并分组累加 · 未缓存时临时打包"]
    TORQ -->|"单 token attention_decode_gqa"| Single["同组查询共享 KV 头 · 保留原有 QK 累加顺序"]
    Single --> SM
    TORQ -->|"RMSNorm、RoPE、嵌入查表"| Other["适配 libllm 布局的 RVV 算子"]
    Quant --> CPU["A210 玄铁 CPU · RVV 1.0"]
    Float --> CPU
    V --> CPU
    Other --> CPU
    CPU --> Output["libllm 根据 logits 选择下一个 token"]
```

**TORQ** 是 EwokOS 的 A210 板级后端，负责按模块、算子名和参数签名选择执行函数。**TORQ-Tile** 是 [玄铁开源的 RISC-V 微内核库](https://github.com/XUANTIE-RV/torq-tile)，采用 Apache-2.0 许可证。注意力的 softmax 也复用了库里的 RVV 指数函数。用户态启用 RVV 后才注册 TORQ 计算设备。

加载模型时，`libllm` 通过 `k3_prepack` 通知 TORQ 准备固定权重。TORQ 在原有内存中将 Q4_K 和 Q6_K 的量化编码按微内核的读取顺序排列一次，保留压缩的量化参数。矩阵占用的字节数和磁盘上的 GGUF 文件都保持不变。若词嵌入和输出层共享权重，查词时只还原要读取的那一行。

预填充时，`q4k_gemm` 和 `q6k_gemm` 每批最多处理 8 个 token，最后一批可以少于 8 个。每个 token 都按 256 个激活值独立计算 INT8 量化比例。同一批共用权重编码和权重的缩放系数（scale），Q4_K 还共用最小值。单 token GEMV 先量化最多 16 个输入块，再按行组连续读取预重排的权重，减少跨组跳读。两条路径按相同的 K 分块顺序使用 FP32 累加。

Q4_K 预填充时，5 至 8 个 token 共用一次权重读取。TORQ 沿用 TORQ-Tile 打包的两组激活，一次加载完整 RVV 向量，拆出高低 4 位，分别与每行的激活值做乘加。每个激活块的校正量只算一次，供所有输出通道复用。每行保留独立的 INT16 点积，扩展到 INT32 后按原顺序累加 FP32 结果，部分和最多占用 1 KiB 临时空间。2 至 4 行沿用四行内核。

Q4_K 的 scale 和最小值按量化组连续存放，相邻输出通道的参数间距从 32 字节缩短到 4 字节。5 至 8 行共享同一组参数。未命中缓存时用 RVV 按批展开。

Q6_K 在同一个 4×1VL 驱动中也支持 2 至 4 行共用权重。每组 16 个权重的低 4 位、高 2 位和 scale 只需读取一次。每行先用两个 INT16 累加器各算 8 项，再扩展到 INT32 相加，避免极值溢出。原版 TORQ-Tile 每次处理两行，处理 8 个 token 需要遍历四次权重，四行共享时降为两次。

单 token GEMV 直接使用 TORQ-Tile 的预排权重和量化激活。Q4_K 将低、高 4 位分开累加。Q6_K 分别累加低 4 位和高 2 位，再用激活之和校正有符号偏移。两种内核都在组内使用 INT16 部分和，扩展到 INT32 后合并，保持原有 FP32 缩放和累加顺序。Q6_K 默认共享模式下，同组相邻输出通道的缓存 scale 间距由 64 字节降至 4 字节，多行 GEMM 也能复用。

预填充时，`libllm` 通过 KUDA 查询可选算子 `attention_prefill_gqa_rows`。当首行可见位置数至少为 16 且头宽不超过 128 时，同一 KV 头下最多 16 个查询共享一块历史数据，每块最多 48 个位置。

1. **K 分块转置**。按头读入公共历史，把 K 转为「特征 × 历史位置」，调用 TORQ-Tile 8×3VL FP32 SGEMM。每个 RVV 通道计算一个历史位置的点积。
2. **因果注意力**。每个查询只补算本行可见的后续位置，独立求最大值并使用 TORQ-Tile 的 RVV 指数函数计算 softmax。
3. **V 连续读取**。按 KV 头读取「历史位置 × 特征」。Qwen3-0.6B 的原始缓存每隔 4 KiB 才能读到同一头的下一个位置，连续布局将步长缩短到 512 字节。跨块保留部分和，最后统一归一化。

更短的前缀或更宽的头沿用四查询分块。原始 KV 缓存仍按 token 排列。每层第一次使用连续 V 缓存时复制已有前缀。此后，投影、偏置、内存复制和填充等操作写入 V 时，同步更新受影响的行。图回放也使用同一写入路径。若中间跳过若干位置，下次读取时再补齐。释放原始 KV 内存时同时释放对应的连续缓存。

最后一个提示 token 和解码仍分别提交单行注意力。可见长度为 16 到 2,048、头宽不超过 128 且覆盖全部查询头时，同一 KV 头的查询共享连续的 V 块。Qwen3-0.6B 每个 KV 头对应两个查询头，内层循环每加载一次 V 向量，分别用两个查询的权重做乘加。K 保持原来的点积顺序，V 按历史位置依次累加。其余情况走原有逐行路径。

内存开销分为五部分。

- **权重重排**最多使用 256 KiB 临时空间。共享分配区中的子矩阵、超出临时空间上限的权重或分配失败时，TORQ 在计算中按块重排。
- **注意力临时区**每个模块预留 32 KiB 存放 FP32 分数，按可见长度容纳 4 到 16 个查询。启用 K 或 V 分块时再预留 32 KiB，供查询和交替使用的 K/V 块复用。卸载模块时释放。超过 2,048 个位置时继续使用原有逐行路径。
- **V 连续缓存**按层分配，每进程上限 64 MiB，每次分配后需保留至少 32 MiB 可用内存。28 层、512 个位置、8 个 KV 头、每头 128 个 FP32 共需 56 MiB。无法分配的层继续用临时区按 48 个位置分块打包，其余层照常使用缓存。
- **权重 scale 缓存**按矩阵存放展开后的 FP32 参数。每进程的基础池为 64 MiB，分配时至少保留 32 MiB 可用内存。超出基础池容量的 Q6_K 矩阵默认可使用 96 MiB 扩展池，包括最后预排的输出层。加 `--q4-cache-extra` 后，Q4_K 和 Q6_K 共享这 96 MiB，两池合计最多 160 MiB。扩展分配时至少保留 128 MiB 可用内存。空间不足或分配失败时按批展开，权重被覆盖或释放后回收缓存。
- **批处理缓冲区**由 `libllm` 分配。当前版本识别到两个 GEMM 算子后会按 128 个 token 预留空间，测试仍按 8 个一批运行。与仅注册 GEMV 的版本相比，本文 1B 模型约多占 33 MiB。全部对照组均有这部分预留。

## 1. 准备环境并构建

构建机需要 Git、GNU Make、Python 3.8+、宿主 C 编译器、`mke2fs` 和 RISC-V bare-metal 工具链。默认前缀是 `riscv64-unknown-elf-`。编译微内核需要 RVV 1.0 的 `__riscv_*` intrinsic 和 C++17 前端。用户态可通过 `CC`、`LD_BIN`、`AR` 指定工具链，`RVV_CC` 可单独指定向量编译器。内核通过 `CROSS_COMPILE` 指定前缀。

```sh
git clone --branch master https://github.com/MisaZhu/ewokos.git
cd ewokos
git submodule update --init projects hardwares
```

已有仓库可在主分支执行 `git pull --ff-only`，再运行上面的子模块更新命令。

从仓库根目录构建镜像。加上 `TORQ_AUTO_FETCH=1` 后，首次构建会通过 CMake 3.18+ 和 Git 下载 [TORQ-Tile v1.0.0](https://github.com/XUANTIE-RV/torq-tile/tree/e3fccdf5464c91ba0e2a59bc29b6b912247a81f2) 的固定提交。后续构建继续传入该参数即可离线复用 `system/build_riscv/a210/torq-tile-fetch/src` 下的源码。执行 A210 系统的 `make clean` 会清除这份缓存。

```sh
make -C hardwares/zhihe/a210/system rootfs TORQ_AUTO_FETCH=1
make -C hardwares/zhihe/a210/kernel ROOTFS="$PWD/system/build_riscv/a210/rootfs.ext2"
```

如果已有 TORQ-Tile 源码，可以执行 `export TORQ_TILE_DIR=/absolute/path/to/torq-tile`。构建时优先使用该路径，其次检查仓库内的 `third_party/torq-tile`。使用本地源码时可跳过 CMake 和下载步骤。默认关闭自动下载，缺少本地源码时 `rootfs` 只构建基础系统。

启用 TORQ 后，生成的 `hardwares/zhihe/a210/kernel/a210-ewokos.img` 内嵌 32 MiB 的 `rootfs.ext2`，包含三个测试程序、模块描述文件和小模型。

## 2. 从 RAM 启动并跑自检

使用板卡匹配的 DTB，根节点的 `compatible` 应包含 `zhihe,a210`。连接 UART4，使用 **115200 8N1** 进入原厂 U-Boot。将镜像和 DTB 放到 TFTP 目录。先检查 `printenv ipaddr serverip kernel_addr dtb_addr`，按实板配置确认地址并替换下面的 DTB 文件名。常用的内嵌镜像地址是 `0x80200000`，DTB 地址是 `0x8c000000`。

```text
tftpboot ${kernel_addr} a210-ewokos.img
tftpboot ${dtb_addr} a210-evb.dtb
fdt addr ${dtb_addr}
fdt print / compatible
booti ${kernel_addr} - ${dtb_addr}
```

确认 TFTP 逐条成功后启动。镜像在 RAM 中运行，复位即可回到原有启动流程。在 EwokOS 登录提示输入 `guest`，默认无密码。

```sh
uname -a
/bin/a210-rvv-check
/bin/a210-rvv-graph
/bin/a210-rvv-bench --check
/bin/a210-rvv-bench --check --no-gemm --no-scale-cache
```

`uname -a` 应显示 `zhihe-a210`。自检依次验证向量加法和缓冲区边界、KUDA 计算图回放和流捕获、两种量化 GEMV、嵌入查表和权重读写。最后两条命令会对比两层 Llama 的逐 token 调用和三 token 调用，逐位核对全部 768 个 logits，并检查最高分 token 和算子调用次数。第二条自检关闭了小模型的多 token GEMM 和跨批 scale 缓存。预期串口标记如下。

```text
TORQ_VEC_ADD_OK vec_add count=259 launches=2
TORQ_GRAPH_OK
TORQ_QUANT_GEMV_OK formats=2 cases=4 rows=17
TORQ_GEMV_COMPARE_OK formats=2 layouts=3 inputs=9
TORQ_Q4_GEMM_OK tokens=2-9 modes=4 layouts=3
TORQ_V_CACHE_OK layers=2 decode_calls=7 write_rows=9 fill_rows=2
TORQ_DECODE_V_OK cases=10 max_error=0
TORQ_GQA_OK cases=7 rows=35 layouts=4
TORQ_LLAMA_FIXTURE_OK positions=3 vocab=256
```

## 3. 用外部文件系统加载完整 GGUF

做 256+1 基准时，用本地的 Qwen3-0.6B Q4_K_M GGUF，记录其 SHA-256，所有组使用同一份文件。

如要复现对话基准，可获取 [Llama-3.2-1B-Instruct-Q4_K_M.gguf](https://huggingface.co/bartowski/Llama-3.2-1B-Instruct-GGUF/blob/main/Llama-3.2-1B-Instruct-Q4_K_M.gguf)，也可使用 [ModelScope 镜像](https://www.modelscope.cn/models/bartowski/Llama-3.2-1B-Instruct-GGUF/files)。该 Llama 文件应为 807,694,464 字节。设置实际路径后核对 SHA-256，预期为 `6f85a640a97cf2bf5b8e764087b1e83da0fdb51d7c9fab7d0fece9385611df83`。macOS 可用 `shasum -a 256 "$TORQ_MODEL"` 核对。

```sh
export TORQ_MODEL="/path/to/Qwen3-0.6B-Q4_K_M.gguf"
sha256sum "$TORQ_MODEL"
```

核对通过后，从仓库根目录构建。

```sh
make -C hardwares/zhihe/a210/system rootfs model-rootfs TORQ_AUTO_FETCH=1
make -C hardwares/zhihe/a210/kernel ROOTFS="$PWD/system/build_riscv/a210/rootfs.ext2"
```

小镜像启动最多使用 128 MiB 的低端 DDR。完整模型通过 U-Boot 传入独立的只读 ext2 文件系统 `system/build_riscv/a210/a210-model.ext2`，其中模型路径为 `/models/model.gguf`。内核构建的 `ROOTFS` 仍使用小的 `rootfs.ext2`。

将本次构建的 Image、模型文件系统和匹配的 DTB 放进 TFTP 目录。下例适用于 DDR 从 `0x80000000` 开始的 4 GiB EVB。先用 `bdinfo` 检查 DRAM 与 U-Boot 的重定位位置，再核对固件保留区。确认 Image、DTB 及其扩展空间、initrd 三者互不重叠且都处于可用地址范围。835 MiB 的示例 initrd 占用 `[0xc8000000, 0xfc300000)`，实际大小变化时重新计算。

```text
tftpboot 0x80200000 a210-ewokos.img
tftpboot 0xc7e00000 a210-evb.dtb
fdt addr 0xc7e00000
fdt print / compatible
fdt resize 0x10000
tftpboot 0xc8000000 a210-model.ext2
setenv a210_rdsize ${filesize}
setenv fdt_high 0xffffffffffffffff
setenv initrd_high 0xffffffffffffffff
booti 0x80200000 0xc8000000:${a210_rdsize} 0xc7e00000
```

每条加载命令都应成功。保存 initrd 的 `filesize` 后再运行其他加载命令。两个 `*_high` 设置用于按指定地址交接 DTB 和 initrd。启动后应看到 `a210: model bootfs at ...` 和 `guest` 登录提示。

## 4. 验证生成并记录性能

启动时应同时更新内核镜像和模型文件系统。前者包含 RV64 单核程序加载后的本核指令同步，后者包含基准程序。

### Qwen3-0.6B Q4_K_M 的 256+1 基准

`256+1` 通过 `llm_generate_ids` 按顺序传入 ID 0 到 255，跳过分词和聊天模板，确保预填充恰好处理 256 个 token。第一个输出 ID 来自预填充，第二个来自一次独立的解码前向计算。因此成功时会看到 `TORQ_CASE workload=pp256-tg1 arch=qwen3` 和 `prompt=256 gen=2 decode_steps=1`。单步延迟看 `decode_ms`。

```sh
/bin/a210-rvv-bench /models/model.gguf torq-tile 256+1 --no-gemm --no-scale-cache --no-gemv-stream
/bin/a210-rvv-bench /models/model.gguf torq-tile 256+1 --no-scale-cache --no-gemv-stream
/bin/a210-rvv-bench /models/model.gguf torq-tile 256+1 --no-gemv-stream
/bin/a210-rvv-bench /models/model.gguf torq-tile 256+1
```

| 顺序 | 预填充 | 跨批 scale 缓存 | 单 token GEMV 读取顺序 |
| --- | --- | --- | --- |
| 1 | 逐 token GEMV | 关 | 逐块跨行组 |
| 2 | GEMM，批内共用 scale | 关 | 逐块跨行组 |
| 3 | GEMM，批内共用 scale | 开 | 逐块跨行组 |
| 4（默认） | GEMM，批内共用 scale | 开 | 在行组内连续读取 |

各组都启用权重预重排。先核对每组的两个 `TORQ_IDS` 逐个相同，再比较相邻两组，分别观察多 token GEMM、跨批缓存和单 token 连续读取的影响。只看整体变化时可先比较第 1 和第 4 组。另加 `--no-prepack` 会同时关闭权重预重排、跨批缓存和连续读取。

只需验证调用时，可先在构建主机上生成两层 Qwen3 测试模型，再按第 3 节将其作为 `TORQ_MODEL` 打包。正式测量时换回完整模型。

```sh
system/build_riscv/a210/toqr-obj/gen-fixture --qwen3 ./tiny-qwen3.gguf
```

### Llama-3.2-1B 的对话基准

改用本节对应的 Llama GGUF 重新打包并启动。基准使用固定提示词 “Explain in one paragraph why the sky appears blue during the day.”、贪心采样和 512 token 上下文，并忽略 EOS。两 token 短测应报告 `prompt=24 gen=2 decode_steps=1`。也可沿用上表的开关逐项测试。

```sh
/bin/a210-rvv-bench /models/model.gguf torq-tile 2
/bin/a210-rvv-bench /models/model.gguf torq-tile 96 --no-gemm --no-scale-cache --no-gemv-stream
/bin/a210-rvv-bench /models/model.gguf torq-tile 96
```

### 对拍分块因果 GQA 和 Q6_K

先用 `/bin/a210-rvv-bench --check` 确认有 `TORQ_GQA_OK cases=7 rows=35 layouts=4`。自检将四种 K/V 开关组合与逐行结果逐元素比较，覆盖 47、48、49 和 2,048 个位置、非整齐的头宽、因果边界和同地址改写 K 或 V。K 转置会改变 FP32 累加顺序，最大绝对误差门槛为 `2e-5`。量化自检还会对拍 Q6_K 逐行、双行与多行路径，包括极值和尾行。

以下命令依次测四查询分块基线、只开 K 转置、只开 V 连续读取、只开 Q6_K 多行共享、全部开启，以及 GQA 和 Q6_K 都逐行计算。基线保留原版 TORQ-Tile 的双行 Q6_K。各组都保留 Q4_K 多行复用和 scale 缓存。如需复现每次提交时重新打包 V 的行为，给各组加上 `--no-v-cache`。

```sh
/bin/a210-rvv-bench /models/model.gguf torq-tile 256+1 --no-k-transpose --no-v-pack --q6-stock --profile
/bin/a210-rvv-bench /models/model.gguf torq-tile 256+1 --no-v-pack --q6-stock --profile
/bin/a210-rvv-bench /models/model.gguf torq-tile 256+1 --no-k-transpose --q6-stock --profile
/bin/a210-rvv-bench /models/model.gguf torq-tile 256+1 --no-k-transpose --no-v-pack --profile
/bin/a210-rvv-bench /models/model.gguf torq-tile 256+1 --profile
/bin/a210-rvv-bench /models/model.gguf torq-tile 256+1 --gqa-serial --q6-serial --profile
```

固定模型、频率和 hart，先核对每组的两个 `TORQ_IDS`。预热后交替测五次，比较 `TORQ_PHASE phase=prefill` 的 `attention_ms` 和 `q6k_ms` 中位数。端到端吞吐对比请去掉 `--profile`。只想逐行验证其中一项时可单独使用 `--gqa-serial` 或 `--q6-serial`。

| 串口输出 | 读法 |
| --- | --- |
| `TORQ_GQA` | 整次生成的批量和单行提交次数，包含解码 |
| `TORQ_CALLS` | 每阶段的 `attention` 是提交次数，`attention_rows` 是处理的 token 行数，`attention_batches` 是批量提交次数 |
| `TORQ_KV` | `k_transpose`、`v_pack` 控制多行路径，`decode_v` 控制单行路径。`v_cache` 表示允许使用连续缓存，`v_cache_bytes` 表示已分配的缓存字节数 |
| `TORQ_ATTN` | `k_pack_ms`、`qk_ms`、`softmax_ms`、`v_fill_ms`、`v_pack_ms` 和 `pv_ms` 分别记录整理 Q 和转置 K、点积和求最大值、计算权重、补齐 V 前缀、临时打包 V 和加权求和。均已计入 `attention_ms`。同步写入 V 的 `v_write_ms` 独立计时 |
| `TORQ_ATTN` 计数 | `k_blocks` 和 `v_blocks` 记录多行打包块数。`single_v_calls` 包括命中连续缓存和临时打包的单行调用，`single_v_blocks` 仅计单行临时打包块数。`v_cache_calls`、`v_write_rows`、`v_fill_rows` 分别是使用缓存的调用数、同步写入行数和补齐行数 |
| `TORQ_GEMV` | `q4_fast`、`q6_fast` 表示是否启用单行优化。各格式实际执行的块数见 `TORQ_Q4_PHASE`、`TORQ_Q6_PHASE` 中的 `fast_tiles` |
| `TORQ_Q6` | `mode` 为 `shared`、`stock` 或 `serial`。`panels` 和 `panel_rows` 只统计共享路径。`saved_passes` 以原版双行为基线，每个三行或四行面板少遍历一次权重，实际内存流量还受缓存影响 |

在八个 token 一批的配置下，每层的前 255 个提示 token 分为 31 批八行和一批七行，最后一个提示 token 单独处理。对于 28 层模型，预填充从 7,168 次提交降到 924 次，其中 896 次为批量，仍处理 7,168 行。解码两组均为 28 次单行提交。

### 对拍单 token GEMV 和 V 增量写入

固定 GGUF、hart、频率和 Q4_K 扩展缓存。下列五组依次使用上一版路径、仅优化 Q4_K、仅优化 Q6_K、仅开启 V 增量写入、三项全开。

```sh
/bin/a210-rvv-bench /models/model.gguf torq-tile 256+1 --q4-cache-extra --no-q4-gemv --no-q6-gemv --no-v-cache --profile
/bin/a210-rvv-bench /models/model.gguf torq-tile 256+1 --q4-cache-extra --no-q6-gemv --no-v-cache --profile
/bin/a210-rvv-bench /models/model.gguf torq-tile 256+1 --q4-cache-extra --no-q4-gemv --no-v-cache --profile
/bin/a210-rvv-bench /models/model.gguf torq-tile 256+1 --q4-cache-extra --no-q4-gemv --no-q6-gemv --profile
/bin/a210-rvv-bench /models/model.gguf torq-tile 256+1 --q4-cache-extra --profile
```

1. 先核对两枚输出 ID 和实际执行的 hart，再比较 `phase=decode`。`--no-q4-gemv` 和 `--no-q6-gemv` 分别切回原单行内核，后者也恢复加载时的 Q6_K scale 布局。对比两种格式的 `gemv_ms`、`fast_tiles` 和 scale 展开次数。
2. `--no-v-cache` 恢复逐次打包。Qwen3-0.6B 全层命中时，解码应有 `v_cache_calls=28 v_write_rows=28 v_fill_rows=0 single_v_blocks=0`。部分命中时同时查看 `v_cache_bytes` 和剩余打包块数。
3. 比较每次运行的 `attention_ms + v_write_ms`，其中 `v_fill_ms` 和 `v_pack_ms` 已计入注意力。最后去掉 `--profile` 重测首尾两组，对比端到端的 `decode_ms`。

### 单独比较 Q6_K 缓存和单 token GQA

以下四组保持 Q4_K 扩展缓存开启，依次测关闭这两项的路径、只开 Q6_K 扩展缓存、只开单行 V 优化和两项全开。`--no-q6-cache-extra` 保留 Q6_K 的基础缓存。`--no-decode-v` 恢复单行参考实现，也影响最后一个提示 token。`--gqa-serial` 同时关闭批量注意力和单行 V 优化。如需排除 V 增量写入的影响，给这四组都加上 `--no-v-cache`。

```sh
/bin/a210-rvv-bench /models/model.gguf torq-tile 256+1 --q4-cache-extra --no-q6-cache-extra --no-decode-v --profile
/bin/a210-rvv-bench /models/model.gguf torq-tile 256+1 --q4-cache-extra --no-decode-v --profile
/bin/a210-rvv-bench /models/model.gguf torq-tile 256+1 --q4-cache-extra --no-q6-cache-extra --profile
/bin/a210-rvv-bench /models/model.gguf torq-tile 256+1 --q4-cache-extra --profile
```

先核对同一 hart 和两个输出 ID，再看 `phase=decode` 的分项。

- **缩放参数**。在 `TORQ_CALLS` 中查看 `q4_scale_tiles` 和 `q6_scale_tiles`，缓存完全命中时两项均为 0。`TORQ_Q6_PHASE` 分列 GEMM、GEMV、命中和展开次数。解码时 `gemm_ms` 应为 0，Q6_K 总耗时按 `q6k_ms + q6_scale_ms` 计算。另看 `load_ms`，预先展开会增加加载工作。
- **内存**。`TORQ_Q4` 和 `TORQ_Q6` 的 `extra_bytes` 分别记录实际扩展占用，两者都已计入 `TORQ_GEMM scale_bytes`。每个 256 列的权重块缓存 16 个 FP32 数。以每块 16 行为例，45,152 个完整 tile 需要约 44.09 MiB。
- **单行注意力**。28 层、8 个 KV 头的模型在解码时可见 257 个位置，每头分成 6 块。开启单行 V 优化后 `single_v_calls=28`。使用 `--no-v-cache` 时 `single_v_blocks=1344`，全层命中时为 0。关闭单行 V 优化后两项均为 0。最后一个提示 token 的工作计入 `phase=prefill`。

### 单独比较 Q4_K 多行 GEMM 和 scale 复用

自检对 2 至 9 个 token 逐位比较原始权重、两种预排缓存布局和四种内核模式。正式测试保持 GQA、Q6_K 和权重预重排设置一致。以下命令依次为四行基线、八行跨步读取、八行连续读取、额外缓存和逐行参考。第 1、2 组对比行数，第 2、3 组对比 scale 布局，第 3、4 组对比缓存预算。第 5 组仍使用批量 GEMM，内部按单行计算。

```sh
/bin/a210-rvv-bench /models/model.gguf torq-tile 256+1 --q4-four --profile
/bin/a210-rvv-bench /models/model.gguf torq-tile 256+1 --q4-strided --profile
/bin/a210-rvv-bench /models/model.gguf torq-tile 256+1 --profile
/bin/a210-rvv-bench /models/model.gguf torq-tile 256+1 --q4-cache-extra --profile
/bin/a210-rvv-bench /models/model.gguf torq-tile 256+1 --q4-serial --profile
```

确认同一 hart、同一 GGUF 和两个输出 ID 一致后，逐轮计算 `q4k_ms + q4_scale_ms` 再取中位数。比较端到端吞吐时去掉 `--profile`。`--q4-cache-extra` 与 `--no-scale-cache`、`--no-prepack` 互斥。

- `TORQ_HART hart_id=...` 显示本次运行的硬件线程编号。当前 A210 只启用一个 hart，内核记录固件通过 a0 传入的编号。旧内核或非单核配置会显示 `unknown`。更新时请同时替换内核镜像和模型文件系统。
- `TORQ_Q4` 的 `mode` 为 `four`、`strided`、`wide`（默认）或 `serial`。`panels` 和 `panel_rows` 统计共享次数与总行数，`saved_passes` 是相对逐行少遍历的次数。`wide_panels` 和 `wide_rows` 只统计其中 5 至 8 行的部分。`extra_bytes` 是实际分配的额外缓存字节数，已计入 `scale_bytes`。
- `TORQ_Q4_PHASE` 按阶段列出 `gemm_ms`、`gemv_ms`，两项之和为 `q4k_ms`。`act_ms` 是其中的激活量化、打包和校正准备时间。只看 Q4_K 的缓存命中和展开次数时，读取本行的 `scale_hits` 和 `scale_expansions`。解码的 `wide_panels` 应为零。
- `TORQ_PHASE` 按首个输出 ID 分成 `prefill` 和 `decode`。最后一个提示 token 的 GEMV 计入预填充。`q4k_ms` 和 `q6k_ms` 包含激活量化，已扣除 scale 展开。`attention_ms` 只计 GQA 注意力。这几项未覆盖归一化、RoPE 和采样等工作。
- `scale_ms` 是 `q4_scale_ms` 和 `q6_scale_ms` 之和，只统计推理中缓存未命中时的展开。全部命中时为零。要测每块都展开的成本，去掉 `--q4-cache-extra` 并加上 `--no-scale-cache`。加载时建立缓存的开销包含在 `load_ms`。
- `TORQ_CALLS` 分阶段列出 GEMM、GEMV、注意力的调用次数和两种量化格式的 scale 展开块数。两阶段、两种格式的展开块数之和应等于 `scale_expansions`。

### 读取计数和时间

保留完整的 `TORQ_PACK`、`TORQ_GEMM`、`TORQ_GEMV`、`TORQ_IDS`、`TORQ_BENCH` 和 256+1 测试额外输出的 `TORQ_CASE`。

| 串口字段 | 核对方法 |
| --- | --- |
| `matrices`、`prepacked_tiles` | 加载时转换的矩阵数和块数。矩阵数随模型而变 |
| `reused_tiles`、`online_tiles` | 直接使用预重排权重和现场重排的块访问次数。预重排全部成功时 `online_tiles=0` |
| `q4k_gemm`、`q6k_gemm` | 多 token 调用次数。第 1 组两者为 0 |
| `scale_bytes`、`scale_hits` | 跨批缓存实际占用的字节数及命中的块访问次数 |
| `scale_expansions`、`batch_reuses` | 推理时按块展开权重 scale 的次数，以及同一批中其余 token 复用该块的次数 |
| `streamed_tiles` | 单 token 路径连续读取的块数，包括最后一个提示 token 的投影 |

同一模型、向量长度和输入输出长度下，各组的 `scale_expansions + scale_hits + batch_reuses` 应相等。`load_ms` 已经包含以微秒计的 `prepack_us`。`scratch_bytes` 只统计预重排的临时空间。比较首次请求时，可以把 `load_ms`、`prefill_ms` 和 `decode_ms` 相加。

`prefill_tps` 衡量提示 token 的处理速度，`decode_tps` 衡量后续解码步数。记录 CPU 频率和工具链版本，预热后跑五次，分别取中位数。单步解码容易受抖动影响。

### A210 实板基线（引入预重排前）

据板测反馈，A210 上的 EwokOS 通过了向量加法、量化 GEMV 和两层 Llama 自检。两层模型检查了三个位置的抽样 logits 和最高分 token，词表大小为 256。

| 模型 | 提示 token | 生成 token | 预填充（token/s） | 解码（token/s） |
| --- | ---: | ---: | ---: | ---: |
| Llama 3.2 1B | 24 | 96 | 0.935 | 0.667 |

### QEMU 功能验证

两层 Qwen3 的 256+1 测试中，四行、八行跨步、八行连续和逐行路径均输出 `37 177`。VLEN 256 下 Q4_K 处理 36,720 行时，四行基线遍历 9,216 个面板，八行路径遍历 4,608 个。该计数表示逻辑上的权重复用次数，实际访存和吞吐需在实板测量。

在 VLEN 128 和 256 下，四种 K/V 布局对拍的最大绝对误差分别为 `1.04308e-7` 和 `9.68575e-8`。两层 Qwen3 测试模型运行 256+1，逐行、四查询基线、单独开启 K、V 或 Q6_K 优化以及全部开启均输出 `37 177`。预填充共处理 512 行，逐行提交 512 次，分块提交 66 次，解码均提交 2 次。VLEN 256 下，默认配置的 Q6_K 共享内循环处理 12,240 行，相比双行内循环少遍历 3,072 次权重。单行 V 的 10 组对拍最大绝对误差为 0。

在 VLEN 128 和 256 下分别验证 48 组常规配置和 8 组限内存配置，两层 Qwen3 的 256+1 均输出 `37 177`。解码阶段，关闭 V 连续缓存时临时打包 24 块，两层都命中时写入 2 行、补齐 0 行、打包 0 块。将 V 缓存限制为只能容纳一层时，另一层临时打包 12 块。

另在仅供测试的镜像中将基础缓存缩小到 64 KiB，触发两层 Qwen3 的扩展分配。开启 Q6_K 扩展缓存后，VLEN 128 和 256 的解码展开次数分别从 96 和 48 降到 0，输出 ID 一致。正式构建的基础缓存仍为 64 MiB。

EwokOS 在 VLEN 128 和 256 下均通过两层模型自检。小模型的三 token 调用使用 10 次 Q4_K GEMM 和 5 次 Q6_K GEMM，输出与逐个调用一致。两层 Qwen3 测试模型在四种配置下都完成 256+1，ID 相同。此前完整 1B 模型读入 147 个张量，24 个提示 token 生成了两个 ID `791 13180`。在 VLEN 256 下，在开启连续读取优化前的三组测试中，输出一致，推理时的 scale 现场展开次数分别为 3,033,728、658,048 和 494,208。模拟器结果仅用于验证功能，吞吐以同一块 A210 上的对照测试为准。

## 常见问题

- **串口未出现登录提示。** 确认 UART4 能与 U-Boot 交互，再检查 DTB 是否匹配、TFTP 传输长度及内存地址。
- **找不到 `a210-rvv-bench` 或计算设备。** 使用 `TORQ_AUTO_FETCH=1` 或指定 `TORQ_TILE_DIR` 重建镜像和文件系统，并核对用户态 RVV 是否启用。
- **链接缺少 `fmaxf` 或 `fabs`。** 核对子模块是否处于 EwokOS 主仓库记录的版本。当前构建从 EwokOS openlibm 提供这些符号。

## 源码位置

| 文件 | 用途 |
| --- | --- |
| `backend.c`、`llama-torq-tile.torq` | 模块注册、参数检查、RVV 分发和 V 写入同步 |
| `quant_gemv_rvv.c` | 权重预重排、scale 复用、激活量化和 TORQ-Tile GEMM/GEMV |
| `tile_gemv_rvv.h` | Q4_K 和 Q6_K 单行整数点积共用的 RVV 操作 |
| `tile_q4_rvv.h` | TORQ-Tile Q4_K 单行 GEMV、多行共享内循环和逐行对照 |
| `tile_q6_rvv.h` | TORQ-Tile Q6_K 单行 GEMV、多行共享内循环、原版双行和逐行对照 |
| `bench.c`、`profile.h`、`probe.c` | 基准、预填充和解码分阶段统计、hart ID 读取 |
| `llama_ops_rvv.c`、`tile_attention_rvv.c` | FP32 微内核、GQA 和按头连续的 V 缓存 |
| `fetch-torq-tile/CMakeLists.txt` | 按需获取固定版本的 TORQ-Tile 源码 |
| `compile_torq.py`、`model_rootfs.py` | 构建板端程序和打包模型文件系统 |

[查看 A210 板级源码和英文说明](https://github.com/MisaZhu/ewokos.hardwares/tree/1a9611befef2f8aba8046e1a548adc0ae08b9e26/zhihe/a210/system/libs/kuda)
