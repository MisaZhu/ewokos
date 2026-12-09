# EwokOS 在 A210 上使用 TORQ-Tile

本指南介绍如何在知合 A210 的玄铁 CPU 上构建和验证 EwokOS 的 RVV 1.0 推理路径。先启动带自检的小镜像，再用 Llama-3.2-1B-Instruct 的 Q4_K_M GGUF 验证完整模型。适用分支见 [EwokOS PR #246](https://github.com/MisaZhu/ewokos/pull/246)。

## 从模型到 CPU

```mermaid
flowchart TD
    GGUF["Llama-3.2-1B Q4_K_M GGUF"] --> LLM["toqr-bench / libllm"]
    LLM -->|"提交算子与参数"| KUDA["KUDA · kuLaunchKernel"]
    KUDA --> TOQR["A210 TOQR 后端"]
    Module["llama-torq-tile.toqr"] -.-> TOQR
    TOQR -->|"Q4_K / Q6_K GEMV"| Quant["分块重排权重并量化激活<br/>TORQ-Tile 整数微内核"]
    TOQR -->|"FP32 GEMV、加法、乘法、SiLU"| Float["TORQ-Tile FP32 微内核"]
    TOQR -->|"RMSNorm、RoPE、注意力、嵌入查表"| Other["适配 libllm 布局的 RVV 算子"]
    Quant --> CPU["A210 玄铁 CPU · RVV 1.0"]
    Float --> CPU
    Other --> CPU
    CPU --> Output["libllm 根据 logits 选择下一个 token"]
```

**TOQR** 是 EwokOS 的 A210 板级后端，负责按模块、算子名和参数签名选择执行函数。**TORQ-Tile** 是 [玄铁开源的 RISC-V 微内核库](https://github.com/XUANTIE-RV/torq-tile)，采用 Apache-2.0 许可证。注意力的 softmax 也复用了库里的 RVV 指数函数。用户态启用 RVV 后才注册 TOQR 计算设备。

在 Q4_K/Q6_K GEMV 中，TOQR 只重排当前计算的权重块，每 256 个激活值动态量化为 INT8，然后调用 TORQ-Tile 微内核，以 FP32 累加并返回结果。GGUF 文件保持原格式。预填充按输入向量调用 GEMV，动态量化可能改变 logits 和生成的 token。

## 1. 准备环境并构建

构建机需要 Git、GNU Make、Python 3.8+、宿主 C 编译器、`mke2fs` 和 RISC-V bare-metal 工具链。默认前缀是 `riscv64-unknown-elf-`。编译微内核需要 RVV 1.0 的 `__riscv_*` intrinsic 和 C++17 前端。用户态可通过 `CC`、`LD_BIN`、`AR` 指定工具链，`RVV_CC` 可单独指定向量编译器。内核通过 `CROSS_COMPILE` 指定前缀。

```sh
git clone --branch toqr-a210-integration https://github.com/luke-opus/ewokos.git
cd ewokos
git submodule update --init projects hardwares
```

已有测试分支时，用 `git pull --ff-only` 更新后再同步子模块。另取一份 TORQ-Tile 源码并检出 [v1.0.0 对应的提交](https://github.com/XUANTIE-RV/torq-tile/tree/e3fccdf5464c91ba0e2a59bc29b6b912247a81f2)。

```sh
git clone https://github.com/XUANTIE-RV/torq-tile.git ../torq-tile
git -C ../torq-tile checkout e3fccdf5464c91ba0e2a59bc29b6b912247a81f2
export TOQR_TILE_DIR="$PWD/../torq-tile"
```

已有对应版本的源码时，直接将 `TOQR_TILE_DIR` 指向其目录。构建脚本以 freestanding 模式编译所需微内核，静态链接进 `toqr-check` 和 `toqr-bench`。从仓库根目录构建镜像。

```sh
make -C hardwares/zhihe/a210/system rootfs
make -C hardwares/zhihe/a210/kernel ROOTFS="$PWD/system/build_riscv/a210/rootfs.ext2"
```

生成的 `hardwares/zhihe/a210/kernel/a210-ewokos.img` 内嵌 32 MiB 的 `rootfs.ext2`，包含两个测试程序、模块描述文件和小模型。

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
/bin/toqr-check
/bin/toqr-bench --check
```

`uname -a` 应显示 `zhihe-a210`。自检依次验证向量加法和缓冲区边界、两种量化 GEMV，以及两层 Llama 的抽样 logits、最高分 token 和分发计数。预期串口标记如下。

```text
TOQR_TORQ_TILE_OK vec_add count=259 launches=2
TOQR_QUANT_GEMV_OK formats=2 cases=4 rows=17
TOQR_LLAMA_FIXTURE_OK positions=3 vocab=256
```

## 3. 用外部文件系统加载完整 GGUF

获取 [Llama-3.2-1B-Instruct-Q4_K_M.gguf](https://huggingface.co/bartowski/Llama-3.2-1B-Instruct-GGUF/blob/main/Llama-3.2-1B-Instruct-Q4_K_M.gguf)，也可使用 [ModelScope 镜像](https://www.modelscope.cn/models/bartowski/Llama-3.2-1B-Instruct-GGUF/files)。文件应为 807,694,464 字节。设置实际路径后核对 SHA-256，预期为 `6f85a640a97cf2bf5b8e764087b1e83da0fdb51d7c9fab7d0fece9385611df83`。macOS 可用 `shasum -a 256 "$TOQR_MODEL"` 核对。

```sh
export TOQR_MODEL="/path/to/Llama-3.2-1B-Instruct-Q4_K_M.gguf"
sha256sum "$TOQR_MODEL"
```

核对通过后，在仍设置了 `TOQR_TILE_DIR` 的环境中构建。

```sh
make -C hardwares/zhihe/a210/system rootfs model-rootfs
make -C hardwares/zhihe/a210/kernel ROOTFS="$PWD/system/build_riscv/a210/rootfs.ext2"
```

小镜像启动最多使用 128 MiB 的低端 DDR。完整模型通过 U-Boot 传入独立的只读 ext2 文件系统 `system/build_riscv/a210/toqr-model.ext2`，其中模型路径为 `/models/model.gguf`。内核构建的 `ROOTFS` 仍使用小的 `rootfs.ext2`。

将本次构建的 Image、模型文件系统和匹配的 DTB 放进 TFTP 目录。下例适用于 DDR 从 `0x80000000` 开始的 4 GiB EVB。先用 `bdinfo` 检查 DRAM 与 U-Boot 的重定位位置，再核对固件保留区。确认 Image、DTB 及其扩展空间、initrd 三者互不重叠且都处于可用地址范围。835 MiB 的示例 initrd 占用 `[0xc8000000, 0xfc300000)`，实际大小变化时重新计算。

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

每条加载命令都应成功。保存 initrd 的 `filesize` 后再运行其他加载命令。两个 `*_high` 设置用于按指定地址交接 DTB 和 initrd。启动后应看到 `a210: model bootfs at ...` 和 `guest` 登录提示。

## 4. 验证生成并记录性能

两 token 测试覆盖模型加载、预填充和一次后续解码。通过后再运行默认的 96 token 测试。

```sh
/bin/toqr-bench /models/model.gguf torq-tile 2
/bin/toqr-bench /models/model.gguf torq-tile
```

基准使用固定提示词 “Explain in one paragraph why the sky appears blue during the day.”、贪心采样和 512 token 上下文，并忽略 EOS。保留串口输出中的 `TOQR_IDS` 和 `TOQR_BENCH`。两 token 测试应产生两个 ID，报告 `arm=torq-tile`、`gen=2`、`decode_steps=1`，并且 `tile_launches`、`q4k_rvv_launches`、`q6k_rvv_launches` 都大于零。

`prefill_tps` 衡量提示 token 的处理速度，`decode_tps` 衡量后续解码步数。首个生成 token 来自预填充。对比同一模型时，固定 GGUF、提示词、生成长度和采样设置。记录 CPU 频率和工具链版本，预热后跑五次，分别取两项吞吐的中位数。

**验证进度。** A210 镜像已交叉编译。EwokOS QEMU 在 VLEN 128 和 256 下均通过两层模型自检，各执行 105 次 RVV 算子，其中 Q4_K GEMV 30 次、Q6_K GEMV 15 次。完整 1B 模型在 QEMU 读入 147 个张量，480 秒内未完成两 token 生成。完整模型实板生成与吞吐待测。

## 常见问题

- **串口未出现登录提示。** 确认 UART4 能与 U-Boot 交互，再检查 DTB 是否匹配、TFTP 传输长度及内存地址。
- **找不到 `toqr-bench` 或计算设备。** 确认用 `TOQR_TILE_DIR` 重建了镜像和文件系统，并核对用户态 RVV 是否启用。
- **链接缺少 `fmaxf` 或 `fabs`。** 核对子模块是否与 PR 锁定的版本一致。当前构建从 EwokOS openlibm 提供这些符号。

## 源码位置

| 文件 | 用途 |
| --- | --- |
| `backend.c`、`llama-torq-tile.toqr` | 模块注册、参数检查和 RVV 分发 |
| `quant_gemv_rvv.c` | 重排量化权重、量化激活并调用 TORQ-Tile 量化微内核 |
| `llama_ops_rvv.c`、`tile_attention_rvv.c` | 接入 FP32 微内核并实现配套 RVV 算子 |
| `compile_toqr.py`、`model_rootfs.py` | 构建板端程序和打包模型文件系统 |

[查看 A210 板级源码和英文说明](https://github.com/MisaZhu/ewokos.hardwares/tree/2224bd1b8669720cdbdca856f28896cc2c6c5064/zhihe/a210/system/libs/kuda)
