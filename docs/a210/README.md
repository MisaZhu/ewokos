# 在知合 A210 上接入 EwokOS 和 TORQ-Tile

EwokOS 在 A210 的玄铁 CPU 上用 RVV 1.0 运行量化 Llama。应用通过 `libllm` 调用 KUDA，板级 **TOQR** 后端把算子分发给 [**XuanTie TORQ-Tile**](https://github.com/XUANTIE-RV/torq-tile) 和配套 RVV 算子。TORQ-Tile 是采用 Apache-2.0 许可证的 RISC-V 微内核库。这篇说明从构建镜像开始，先用串口验证算子，再装入完整 GGUF 测量预填充和解码。

MNN 的 [TORQ delegate](https://github.com/alibaba/MNN/pull/5197) 通过知合 TORQ SDK 把预编译图交给 A210 NPU。EwokOS 本文的路径使用玄铁 CPU 的 RVV 指令，直接读取 GGUF。下方步骤适用于 [EwokOS 草稿 PR #246](https://github.com/MisaZhu/ewokos/pull/246)。

## 执行路径与算子覆盖

```mermaid
flowchart TD
    GGUF["Llama-3.2-1B Q4_K_M GGUF"] --> LLM["toqr-bench / libllm"]
    Prompt["提示词"] --> LLM
    LLM --> KUDA["libkuda · kuLaunchKernel"]
    Manifest["llama-torq-tile.toqr"] -.-> TOQR["A210 TOQR 后端"]
    KUDA -->|算子和参数| TOQR
    TOQR -->|量化 GEMV| Pack["重排当前权重块<br/>每 256 个激活值动态量化为 INT8"]
    Pack --> Quant["TORQ-Tile 整数微内核<br/>FP32 输出"]
    TOQR -->|FP32 GEMV、加法、乘法、SiLU| FP32["TORQ-Tile FP32 微内核"]
    TOQR -->|归一化、RoPE、注意力、嵌入| RVV["配套 RVV 算子"]
    Quant --> CPU["A210 玄铁 CPU · RVV 1.0"]
    FP32 --> CPU
    RVV --> CPU
    CPU --> Output["libllm 读取 logits，选出下一个 token"]
```

| 算子 | 实现 |
| --- | --- |
| Q4_K、Q6_K 矩阵向量乘 | TORQ-Tile 的 INT8 × 4/6 位权重微内核，用于投影和输出 logits |
| FP32 矩阵向量乘、残差加、逐元素乘、SiLU | TORQ-Tile 的 FP32 RVV 微内核 |
| GQA（分组查询注意力） | RVV 点积与加权求和，softmax 复用 TORQ-Tile 的向量指数 |
| RMSNorm、RoPE、Q4_K/Q6_K 嵌入查表 | 配套 RVV 算子，直接使用 libllm 的数据布局 |

TOQR 按模块、算子名和参数签名绑定算子。原始 GGUF 权重仍以压缩格式驻留内存，只在计算当前分块时重排。动态 INT8 激活会改变部分 logits，可能影响生成的 token。预填充按输入向量调用 GEMV。这个模块只分发 RVV 算子，用户态 RVV 可用时才注册计算设备。

## 准备板卡和工具链

- 使用能启动原厂 U-Boot/OpenSBI 的 A210。连接调试口 UART4，终端设为 **115200 8N1**，确认能看到 U-Boot 提示符并输入命令。
- 准备这块板所用的 DTB 和可用的 TFTP 服务。DTB 的根节点 `compatible` 应包含 `zhihe,a210`。例如，已装 Linux 的 4 GiB A210 EVB 可以使用与当前固件匹配的 `/boot/a210-evb.dtb`。完整模型的地址示例使用该 EVB 的 DDR 布局。
- 构建机需要 Git、GNU Make、Python **3.8 或更新版本**、宿主 C 编译器、`mke2fs` 与 RISC-V bare-metal 工具链。默认工具链前缀为 `riscv64-unknown-elf-`。构建向量算子需要 RVV 1.0 的 `__riscv_*` intrinsic 和 C++17 前端。TORQ-Tile 以 freestanding 模式编译，链接时使用 EwokOS SDK。
- 工具链使用其他前缀时，为用户态 Makefile 指定对应的 `CC`、`LD_BIN` 和 `AR`，并按需设置 `CXX`、`AS`。可用 `RVV_CC` 单独指定支持 C++17 的向量编译器，默认沿用 `CC`。内核 Makefile 使用 `CROSS_COMPILE` 选择工具链前缀。

## 1. 拉取源码并构建镜像

新 checkout 使用草稿 PR 的测试分支。已有该分支时，用 `git pull --ff-only` 更新，再执行子模块命令。

```sh
git clone --branch toqr-a210-integration https://github.com/luke-opus/ewokos.git
cd ewokos
git submodule update --init projects hardwares

git clone https://github.com/XUANTIE-RV/torq-tile.git ../torq-tile
git -C ../torq-tile checkout e3fccdf5464c91ba0e2a59bc29b6b912247a81f2
export TOQR_TILE_DIR="$PWD/../torq-tile"

make -C hardwares/zhihe/a210/system rootfs
make -C hardwares/zhihe/a210/kernel ROOTFS="$PWD/system/build_riscv/a210/rootfs.ext2"
```

这里固定使用 [TORQ-Tile v1.0.0](https://github.com/XUANTIE-RV/torq-tile/tree/e3fccdf5464c91ba0e2a59bc29b6b912247a81f2)。如果源码已在本地，把 `TOQR_TILE_DIR` 指向该版本的源码目录即可。构建将所需微内核、TOQR 模块、两个测试程序和小模型打入 `system/build_riscv/a210/rootfs.ext2`。内核构建把这个 32 MiB 文件嵌进 `hardwares/zhihe/a210/kernel/a210-ewokos.img`。

## 2. 从 RAM 启动并检查板级接口

把 `a210-ewokos.img` 和匹配的 DTB 放进 TFTP 目录，复位并中断 U-Boot 倒计时。用 `printenv ipaddr serverip kernel_addr dtb_addr` 检查现有设置。下例使用默认的 `kernel_addr=0x80200000`、`dtb_addr=0x8c000000`。按当前板的配置选择地址，并将 DTB 文件名改成你放进 TFTP 目录的实际名称。

```text
tftpboot ${kernel_addr} a210-ewokos.img
tftpboot ${dtb_addr} a210-evb.dtb
fdt addr ${dtb_addr}
fdt print / compatible
booti ${kernel_addr} - ${dtb_addr}
```

逐条确认 TFTP 成功，再执行 `booti`。镜像仅在 RAM 中运行，复位即可回到板子的常规启动流程。看到 EwokOS 登录提示后输入 `guest`。默认账户无密码。登录后按以下顺序测试。

```sh
uname -a
/bin/toqr-check
/bin/toqr-bench --check
```

`uname -a` 应显示 `zhihe-a210`。测试通过时串口包含以下标记。

```text
TOQR_TORQ_TILE_OK vec_add count=259 launches=2
TOQR_QUANT_GEMV_OK formats=2 cases=4 rows=17
TOQR_LLAMA_FIXTURE_OK positions=3 vocab=256
```

`toqr-check` 验证向量加法、向量尾部和缓冲区边界。`--check` 用独立重建的 INT8 激活和 FP64 点积校验两种量化 GEMV，再检查两层 Llama 在三个位置的抽样 logits、最高分 token 和实际分发计数。嵌入式启动最多使用 128 MiB 低端 DDR，适合跑这些自检。

## 3. 打包完整 GGUF 并启动模型镜像

下载 [Llama-3.2-1B-Instruct-Q4_K_M.gguf](https://huggingface.co/bartowski/Llama-3.2-1B-Instruct-GGUF/blob/main/Llama-3.2-1B-Instruct-Q4_K_M.gguf)，也可使用 [ModelScope 镜像](https://www.modelscope.cn/models/bartowski/Llama-3.2-1B-Instruct-GGUF/files)。文件应为 **807,694,464 字节**。从 EwokOS 仓库根目录执行下列命令，先把 `TOQR_MODEL` 换成实际路径。macOS 可用 `shasum -a 256 "$TOQR_MODEL"` 核对相同摘要。

```sh
export TOQR_MODEL="/path/to/Llama-3.2-1B-Instruct-Q4_K_M.gguf"
sha256sum "$TOQR_MODEL"
```

预期 SHA-256 为 `6f85a640a97cf2bf5b8e764087b1e83da0fdb51d7c9fab7d0fece9385611df83`。核对后构建完整模型文件系统。

```sh
make -C hardwares/zhihe/a210/system rootfs model-rootfs
make -C hardwares/zhihe/a210/kernel ROOTFS="$PWD/system/build_riscv/a210/rootfs.ext2"
```

`system/build_riscv/a210/toqr-model.ext2` 是约 835 MiB 的独立只读 ext2，包含系统文件和 `/models/model.gguf`，作为外部 initrd 传入。内核构建的 `ROOTFS` 仍指向小的 `rootfs.ext2`。将新的 `a210-ewokos.img`、`toqr-model.ext2` 和匹配的 DTB 放进 TFTP 目录。

下例采用 4 GiB EVB 布局，DDR 从 `0x80000000` 开始。在 U-Boot 中先用 `bdinfo` 核对 DRAM 区间和 U-Boot 的重定位位置，并按板卡固件核对内存保留区。确认 Image、DTB 及其扩展空间、initrd 将占用的区间均可用且互不重叠，再执行下面的命令。示例 initrd 的范围是 `[0xc8000000, 0xfc300000)`，文件大小变化时用实际字节数重新核算。

```text
tftpboot 0x80200000 a210-ewokos.img
tftpboot 0xc7e00000 a210-evb.dtb
fdt addr 0xc7e00000
fdt print / compatible
fdt resize 0x10000
tftpboot 0xc8000000 toqr-model.ext2
setenv toqr_rdsize ${filesize}
setenv fdt_high 0xffffffffffffffff
setenv initrd_high 0xffffffffffffffff
booti 0x80200000 0xc8000000:${toqr_rdsize} 0xc7e00000
```

`filesize` 会随加载更新，务必在模型文件系统下载成功后立即保存其长度。两个 `*_high` 设置让 U-Boot 按指定地址交接 DTB 和 initrd，以上环境变量仅用于本次启动。EwokOS 会检查 DTB、DRAM 和保留区，成功时串口会先打印 `a210: model bootfs at ...`，再出现 `guest` 登录提示。

## 4. 在 A210 上运行和测速

先生成两个 token，覆盖模型加载、预填充和至少一步解码。确认能完成后，再进行默认的 96 token 测试。

```sh
/bin/toqr-bench /models/model.gguf torq-tile 2
/bin/toqr-bench /models/model.gguf torq-tile
```

运行器使用英文提示词 “Explain in one paragraph why the sky appears blue during the day.”，采用贪心采样与 512 token 上下文，测试时忽略 EOS。保留串口里的 `TOQR_IDS` 和 `TOQR_BENCH`。两 token 测试应返回两个 ID，并报告 `arm=torq-tile`、`gen=2`、`decode_steps=1`。这个 GGUF 应有非零的 `tile_launches`、`q4k_rvv_launches` 与 `q6k_rvv_launches`。

| 字段 | 用途 |
| --- | --- |
| `prefill_tps` | 预填充平均每秒处理的提示 token 数 |
| `decode_tps` | 每秒执行的后续解码步数。首个生成 token 来自预填充 |
| `TOQR_IDS` | 使用相同提示和采样设置时，用于比较生成结果 |

比较性能时使用相同的 GGUF、提示、生成长度和采样设置。在同一块板上记录 CPU 频率和工具链版本，预热后运行五次，分别取 `prefill_tps` 和 `decode_tps` 的中位数。和其他硬件比较时，同时记录各自的运行配置。

## 验证结果和排查

- **已有结果。** 已交叉编译 A210 镜像。EwokOS QEMU 在 VLEN 128 和 256 下通过两层模型检查，每次执行了 105 次 RVV 算子，其中 30 次 Q4_K GEMV、15 次 Q6_K GEMV。
- **待实板验证。** 完整 1B 模型在 QEMU 读入了 147 个张量，两 token 运行在 480 秒内未完成。实板上需验证完整模型的生成结果和吞吐，并保留使用的工具链版本。
- **串口无登录提示或提示内存布局无效。** 先确认 UART4 能与原厂 U-Boot 交互，再核对匹配的 DTB、TFTP 传输字节数和 Image、DTB、initrd 的地址范围。完整模型启动应出现 `a210: model bootfs`。
- **找不到 `/bin/toqr-bench` 或找不到计算设备。** 检查启动的是本次构建的镜像和文件系统，构建时启用了 `TOQR_TILE_DIR`。如果程序存在但没有计算设备，核对内核与硬件子模块的版本以及用户态 RVV 支持。
- **链接提示 `fmaxf`、`fabs` 等未定义。** 检查两个子模块是否已更新到当前 PR 锁定的位置。当前构建脚本从 EwokOS 的 openlibm 提供这些符号。

## 源码入口

板级接入集中在 `hardwares/zhihe/a210/system/libs/kuda/`。新增算子时，在 `backend.c` 的模块表定义算子名和参数宽度，在分发处校验形状和缓冲区，再调用对应的 RVV 实现。模块由 `libllm` 加载并通过 `kuModuleGetFunction` 取算子入口。涉及 TORQ-Tile 源码时，用 `compile_toqr.py` 列出需要编译的微内核。

| 文件 | 职责 |
| --- | --- |
| `backend.c`、`llama-torq-tile.toqr` | 注册模块、校验 launch 参数，选择算子 |
| `quant_gemv_rvv.c` | GGUF 分块重排和 INT8 激活量化，调用 TORQ-Tile 量化 GEMV |
| `llama_ops_rvv.c`、`tile_attention_rvv.c` | FP32 微内核接线、归一化、RoPE、注意力和嵌入查表 |
| `compile_toqr.py`、`model_rootfs.py` | 交叉编译、生成测试模型、打包含 GGUF 的启动文件系统 |

[板级代码及英文构建说明](https://github.com/MisaZhu/ewokos.hardwares/tree/2224bd1b8669720cdbdca856f28896cc2c6c5064/zhihe/a210/system/libs/kuda)
