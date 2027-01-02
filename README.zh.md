<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/ewokos_1280_transparent.png">
    <img alt="EwokOS logo" src="docs/images/ewokos_1280_white.png" width="200">
  </picture>
</p>

# EwokOS

> 语言: [English](README.md) | **中文**

[![EwokOS Cover](https://img.shields.io/badge/EwokOS_cover-live-0e7c6b)](https://misazhu.github.io/ewokos/webpages/)
[![GitHub commit activity](https://img.shields.io/github/commit-activity/m/MisaZhu/ewokos)](https://github.com/MisaZhu/ewokos/commits/main/)
[![GitHub License](https://img.shields.io/github/license/MisaZhu/ewokos)](https://github.com/MisaZhu/ewokos/blob/main/LICENSE)

EwokOS 是一个**为 AI 时代边缘计算准备的**轻量级微内核操作系统，已适配众多平台：QEMU、Raspberry Pi 家族、x86、RISC-V、Qualcomm 8gen3、NVIDIA Jetson Orin Nano、掌机等。EwokOS **不是 Linux 或任何其他现有操作系统的改造或分支** —— 内核、用户空间服务、GUI/窗口系统和原生 C 库（`libewoksys`）全部为本项目从零编写，仅在其上集成可移植的第三方库（zlib、wolfssl、FreeType 等）和交叉工具链运行时。项目由一个小内核和庞大的用户空间栈组成 —— 核心服务、存储、图形、类 X 桌面、网络和板级驱动 —— 系统因此保持弹性可组合，驱动和应用模块可在运行时替换和升级。标准图形和计算 API（GLES2/EGL、Vulkan、OpenCL 和兼容 CUDA 的 KUDA）让应用使用软件后端或板级后端，并在受支持的板卡上进行端侧量化 LLM 推理（见[为什么 EwokOS 适合 AI 时代](#为什么-ewokos-适合-ai-时代)）。EwokOS 同样是操作系统学习、系统 bring-up 和动手实验的实用平台。

**→ [EwokOS 在线封面](https://misazhu.github.io/ewokos/webpages/)** —— 数据驱动的双入口封面页：运行中系统的截图画廊，以及 kuda/kudacc 平台全景（5 个 BSP、4 个编译器后端、编译/加载管线与上层工具集）（[源码](docs/webpages/index.html)）。

## 作者

Misa.Z 

## 仓库内容

本仓库是 EwokOS 的主源码树，包含：

- 微内核核心与架构层
- 基础用户空间、libc 组件、shell 和系统守护进程
- GUI、显示、音频和图像库
- 类 X 窗口系统和桌面应用
- 网络工具与服务，如 SSH、SCP、Telnet、HTTP 和 ping
- 面向 QEMU、Raspberry Pi、x86、RISC-V、掌机及各种板卡变体的机器移植
- 通过 `projects/` 子模块提供的额外软件（浏览器、模拟器、游戏、GPU API 栈），以及 `hardwares/*/` 下的机器本地应用
- 通过 `devtools/` 子模块提供的原生 GNU 开发工具链（GNU make、binutils、GCC/G++ 在 EwokOS 内部运行）

构建方式刻意以机器为中心：没有一个单体式的顶层构建，而是 `porting.qemu/` 或 `hardwares/*/` 下的每个目标各自提供内核与 rootfs 配方。

## 最新进展

当前分支中可见的近期工作包括：

- **Trace（tracefs）**：`tracefsd` 在 `/sys/kernel/tracing` 挂载 Linux 风格 tracefs（`trace_marker`、`trace`、`trace_pipe`、`tracing_on`、`events/sched/*/enable`、`set_event`、`current_tracer`）；内核 ftrace 文本 ring 记录 `sched_switch`/`sched_waking`/`sched_wakeup` 与用户 `trace_begin`/`trace_end`/`TRACE_SCOPE`/原始 marker；`/bin/trace info|start|stop|clear|record|dump` 封装这些文件并导出 Perfetto 可读文件（默认 `/tmp/trace.txt`）（见 [wiki 36](docs/wiki/36-trace.zh.md)，[English](docs/wiki/36-trace.md)）
- **IPC 快速路径**（aarch64）：`IPC_FAST` 寄存器会合（参数直接坐系统调用寄存器、同核直接交接给服务工作线程、回复写回调用方寄存器——零负载拷贝）与 `IPC_FAST_BUF` 折叠等待（同步回复单拷贝进调用方捕获的缓冲，GET_RETURN 折进 CALL）透明加速每一次同步 IPC，`IPC_NO_FAST_BUF` 为退出基线；vfsd 等待队列调用、sessiond reload 与 HID 驱动已迁移到寄存器路径，`CAP_SHM` 新增能力授权的共享内存附着（`shm_cap_mint`/`shm_cap_map`，主人铸造、uuid 钉住）——新增的 `ipcbench`/`ipcecho` 试验对覆盖这些路径（见 [wiki 09](docs/wiki/09-ipc.zh.md)，[English](docs/wiki/09-ipc.md)）

- **原生 GNU 工具链**（`devtools/` 子模块）：GNU make 4.4.1、binutils 2.43.1 与 GCC/G++ 14.2.0 现已在 EwokOS *内部*运行（aarch64）——guest 里 `gcc -o test test.c` 与 `make` 直接链接 SDK 与 EWOK_STL，无需宿主交叉编译器。在任意机器的 `system/` 目录执行 `make dev` 构建（见 [devtools/README.zh.md](devtools/README.zh.md)，[English](devtools/README.md)）

- **lighttpd Web 控制台**（`projects/lighttpd`）：上游 lighttpd 1.4.85 的静态移植，原生 wolfSSL TLS（`mod_wolfssl`，全程无 OpenSSL）；自带 `www` 根目录提供实时 `sysinfo`/`top`/`svcinfo` 仪表盘（由新增的 `-j` JSON 输出模式供数）和浏览器内终端，已接入 `virt` 启动流程
- `xeyes`：经典 X11 眼睛演示，重建为无边框透明的 `XWIN_STYLE_SPRITE` 窗口，瞳孔通过新增的 `X_DCNTL_GET_POINTER` xserverd 控制项跟随全屏指针
- 平台目录整理：`hardwares/virt.riscv` 更名为 `hardwares/qemu.riscv`，`x2lite.rk3128` 迁入 `hardwares/powkiddy/rk3128`（`HW=virt` 等构建标识符保持不变）
- 动态 DMA / 连续共享内存分配：`sys_dma` 和 `shm_contig` 现在是**通用可分配 RAM 上的范围约束**，不再是静态预留区 —— 连续内存按需申请（`mm_alloc_contig` 配合页面迁移整理），空闲页面可被所有进程复用；旧的多块 DMA 注册 API 和 cacheable 标志变体已移除，`sysinfo` 报告实时占用而非配置的池大小
- Qualcomm 8gen3（Adreno 690）上的 Vulkan：`projects/vulkan` 栈在板卡上运行真实的 GPU 图形/计算 dispatch，`vkolddisp` 现在是一个接到 `/bin/shell` 的复古 CRT 终端；一次全屏 GPU 卡死被定位到协作式光栅化器"每个带纹理三角形一个 workgroup"的 dispatch 形态，并通过把全屏覆盖细分为网格 mesh 修复（像素级精确，保留 GPU 路径）
- 四个真实 GPU 后端共享同一个 **OpenGL ES 2.0 / EGL** 前端：Raspberry Pi 5（VideoCore VII / V3D 7.1）、Raspberry Pi 4/CM4（VideoCore VI / V3D 4.2，`raspix` 镜像）、Qualcomm 8gen3（Adreno 690，mesa freedreno/ir3）和 NVIDIA Jetson Orin Nano（GA10B Ampere，手写 NIR → sm_87 SASS 编译器）—— 同样的 GLES 应用无需改源码即可在 CPU 或任一 GPU 上运行
- **KUDA**（`projects/kuda`）：兼容 CUDA 驱动 API 的计算层（`kuInit`/`kuModuleLoad`/`kuLaunchKernel`、stream、event、occupancy），拥有机器无关核心、CPU 模拟回退和按机器划分的 BSP 后端；CUDA 兼容的 **graph**（`cuGraph*` 面 + 流捕获）在 GA10B 上以一次门铃回放整批发射，在 Adreno 690、SpacemiT K3、A210 TORQ 与 raspi5 VideoCore VII 上经各自 BSP 的发射分发生效有序回放（见 [wiki 32](docs/wiki/32-kuda-graph.zh.md)）；在 Adreno 690 上，其批量化/链式计算 launch 驱动量化 LLM 推理达到约 50 tok/s（Llama-3.2-1B Q4_K_M）和约 15.6 tok/s（Qwen3-4B Q4_K_M），均为板卡实测
- **kudacc**（`projects/kudacc`）：全自研、nvcc 形态的 CUDA 设备编译器 —— 一份 `.cu` 源码同时产出 sm_87 cubin（GA10B）、Adreno 690 `ops.q8b` 镜像、V3D 7.1 `ops.v3d` 镜像（raspi5 VideoCore VII QPU）**与** RV64+RVV `.rvk` PIC 镜像（SpacemiT K3 A100 核，RV64GCV + IME2），装进同一个 `kfatbin` 容器，回路里没有任何 NVIDIA 工具链或虚拟机；在 Orin Nano 上，[Llama、Qwen 和 Gemma](docs/benchmark/orin-nano-step-by-step.zh.md#orin-kudacc-nvcc) 各生成 1000 个 token，正文均与 nvcc 对照逐字节一致。[同程序对照](docs/benchmark/orin-nano-step-by-step.zh.md#orin-kudacc-three-final)中，kudacc 相对 nvcc 的解码吞吐依次为 **−1.66%（tanh320）、+1.34% 和 +4.53%（后两项为 §8.130 的 P 版）**。新版 final3 单轮为 91.75、27.56 和 18.60 tok/s，尚无同程序 nvcc 对照。在 raspi5 上 39 kernel 的 `ops.v3d` 已板级验证（`llm --selftest` 0 FAIL / 504 PASS，q6k 212 字节 pad 重排后量化解码约 15.5 tok/s）；RV 路径已经 QEMU 验证（内置算子 + 57 个自定义 CUDA kernel）并在 K3 上板级验证，GGUF LLM 推理已跑在编译模块上（见 [wiki 31](docs/wiki/31-kudacc.zh.md)）
- **KUDA 上的 PyTorch**（`projects/PyTorch`）：推理优先的 PyTorch 兼容 `torch` 子集 —— `libtorch.a` C 核心 + 静态 `_torch` CPython builtin + 纯 Python `torch`/`torch.nn` 包 —— 算子在 CPython 3.12 移植上经 KUDA dispatch；计算层的第一个框架级消费者，经 83 断言 C 自测、23 用例 guest 套件与 cpu/kuda 双设备 MLP demo 验证（见 [wiki 29](docs/wiki/29-pytorch.zh.md)）
- **KUDA 上的 vLLM**（`projects/vLLM`）：vLLM 兼容的推理服务子集 —— 离线 `LLM`/`SamplingParams` 引擎，带 continuous batching 与 paged KV 块（copy-on-write fork、前缀缓存），GGUF / HuggingFace safetensors / npz 加载，Q4_K/Q6_K 权重保持量化并经 KUDA `q4k_gemv`/`q6k_gemv` 内核计算，外加 OpenAI 兼容 HTTP 服务器（`/v1/models`、`/v1/completions`、`/v1/chat/completions`，支持 SSE 流式）—— torch 子集之上的纯 Python，经 67 项宿主/guest 引擎测试、13 项 OpenAI 协议检查与 QEMU virt 上宿主→guest 真实服务验证（见 [wiki 30](docs/wiki/30-vllm.zh.md)）
- **玄铁 A210 上的 TORQ-Tile 加速**。KUDA 的 TORQ 后端为玄铁 CPU 提供基于 RVV 1.0 的量化 Llama 推理路径。量化 Q4_K/Q6_K 和 FP32 运算复用 [TORQ-Tile](https://github.com/XUANTIE-RV/torq-tile) 微内核，其余模型算子也使用 RVV。运行 `git submodule update --init projects hardwares` 初始化子模块。执行 `make -C hardwares/zhihe/a210/system rootfs TORQ_AUTO_FETCH=1` 可按需下载 TORQ-Tile，也可以用 `TORQ_TILE_DIR` 指定本地源码。见 [A210 构建与性能验证说明](docs/a210/README.md)。
- **OpenCL 1.2**（`projects/opencl`）和 **Vulkan 1.0**（`projects/vulkan`）栈：标准 Khronos 风格 API，始终存在一个 CPU 设备，在有 CL 计算路径的机器（V3D CSD / Adreno）上再加一个 GPU 设备；SPIR-V 在 CPU 上解释执行或转译为片上 GLSL 计算着色器，GPU 子集之外像素级精确地回退到 CPU
- 新机器移植：`hardwares/qcom/8gen3/`（Radxa Dragon SC8280XP，UEFI + PXE 启动，NVMe rootfs，Adreno 690 GPU + Hexagon NPU）和 `hardwares/nvidia/orin.nano/`（Jetson Orin Nano Tegra234，UEFI 启动，GA10B GPU，完整安全启动链，计算/3D 已板卡验证）
- AArch64 上的运行时动态加载（`dlopen`/`dlsym`/`dlclose`）：用户空间 ELF 动态加载器（`libdl`），基于新的内核匿名映射窗口，具备真正的按页 **W^X** 权限、cache 同步 syscall，以及构建期生成的宿主 ABI 导出表 —— 已在 `porting.qemu` 上通过自测试启动验证（见[动态库支持](#动态库支持dlopen)）
- Ext3 移植为默认根文件系统，并扩展 ext4 支持（extent 树、64 位组描述符/flex_bg、metadata_csum）：`sdfsd` 提供带日志、崩溃安全的 ext3/ext4，无日志时自动以 ext2 兼容模式回退；内核 boot loader 直接读取 ext2/ext3/ext4
- SD 卡写入性能改进，包括 Raspberry Pi SD 驱动提速、移除逐次写入校验，以及针对 ext3 调优的写缓存刷写；Raspberry Pi 5 的 SD 总线还在启动后切换到 50 MHz 高速模式
- 通过架构加速的 `graph_rotate_to_arch` 路径（ARM、AArch64、x86）和更快的显示守护进程提升显示旋转速度
- 较大的项目（browser、`macemu`、`minivmac`、`nesemu`、`opengl`、`video`、`saver`）迁入新的 `projects/` 树
- `opengl` 栈现在基于 `portablegl` 暴露标准 **OpenGL ES 2.0 / EGL** API（`libGLESv2`/`libEGL`），在 Raspberry Pi 5、Qualcomm 8gen3 和 Jetson Orin Nano 上有真实 GPU 加速，且窗口缩放时保持启用
- `macemu` HiDPI 模式支持
- `system/` 构建树中简化、重写的 Makefile

以上条目直接来自当前 checkout 的最新提交，反映的是活跃开发状态而非历史路线图文本。

## 架构概览

EwokOS 遵循面向微内核的设计：

- 内核处理底层内存管理、调度、中断、IPC、信号量、信号和进程状态
- 用户空间服务实现大部分系统行为，包括启动编排、服务发现、文件系统、显示管理和网络
- 图形建立在 framebuffer/显示服务加类 X 窗口系统之上
- 网络通过用户空间驱动和守护进程实现
- 机器移植提供每个目标的 BSP、启动胶水代码、存储驱动、中断/定时器设置和部署流程

### 核心运行流程

高层流程如下：

1. 内核启动并初始化 MMU、IRQ、DMA/共享内存、调度器状态和平台服务。
2. 内核启动 `/sbin/init`。
3. `init` 启动核心用户空间服务，如 `core`、`vfsd` 和存储辅助进程。
4. 机器特定的 init 脚本拉起控制台、GUI、网络和 X 会话。
5. 启用 X 时，默认桌面会话启动窗口管理器和桌面工具。

## 为什么 EwokOS 适合 AI 时代

AI 驱动的开发和 AI 工作负载都偏好小巧、可重组、对快速变化宽容的系统。EwokOS 的微内核设计恰好提供了这些特质：

- **弹性的系统配置。** 内核保持最小化；其余几乎所有部分 —— 文件系统、显示、网络、驱动 —— 都是按目标组装的用户空间服务。每个机器移植用独立的配方组合自己的 rootfs（`make basic` / `network` / `gui` / `x`），系统可以通过增删模块从无头传感器节点伸缩到完整 GPU 桌面，而不需要重构内核。AI agent（或产品线）可以通过重组现有服务生成新的设备配置。
- **驱动和服务可在运行时替换。** 驱动是注册到 `core` 服务注册表的普通进程，不是内核代码。注册表明确允许旧持有者退出后由替换进程重新注册同一个服务 id，因此升级驱动或守护进程只需放入新二进制并重启它 —— 无需重编内核、无需重启系统，客户端通过同一 id 重新发现服务。有 bug 的 AI 生成驱动在用户空间崩溃后即可被换掉，而不会让整个系统 panic。
- **应用模块自我升级。** 借助 `dlopen` 插件机制（AArch64，内核强制 W^X），应用可以在运行时从 `/lib` 加载新的 `ET_DYN` 模块，对接稳定的宿主 ABI。交付一个新能力 —— 编解码器、算子内核、UI 插件 —— 只需把一个 `.so` 拷进 rootfs，而不必重新链接或重刷应用。结合上述按服务升级，系统支持持续的、渐进式的演化，而非单体镜像更新。
- **AI 工作负载已在设备上运行。** KUDA 计算层在 Adreno 690 上驱动量化 LLM 推理（Llama-3.2-1B Q4_K_M 约 50 tok/s），Hexagon NPU 有原生测试栈。统一的计算 API 让应用在使用不同板级执行路径时复用上层代码。PyTorch 兼容推理子集（`projects/PyTorch`）已通过 CPython 3.12 移植把同一族算子带给普通 `torch` Python 代码，vLLM 兼容服务子集（`projects/vLLM`）再把它变成带 OpenAI 兼容 HTTP 端点的 batching 推理引擎。
- **AI agent 能真正掌控的代码库。** 内核小到可以通读，没有宿主 libc 或发行版依赖链，QEMU 流程在笔记本上即可提供完整的构建 → 启动 → 测试闭环（`make && make run`）。这使 EwokOS 成为 AI 辅助操作系统开发的实用基底：agent 能理解整个系统、修改一个驱动或服务，并在几分钟内于模拟器中验证改动。

## 亮点

- 微内核核心，含调度、VM/MMU 支持、IPC、信号、信号量和 SMP 感知代码路径
- 用户空间服务，包括 `init`、`core`、`vfsd`、`sdfsd`、`displaymand`、`xserverd`、`netd`、`sshd`、`telnetd` 和 `httpd`
- 原生 GUI 与桌面栈，含 framebuffer 渲染、主题化窗口管理器和图形应用
- 网络工具，包括 `ssh`、`scp`、`ping`、`host`、HTTPS 测试工具和 WebSocket 测试工具
- 多个机器移植，覆盖 QEMU、Raspberry Pi 家族、x86、RISC-V、掌机设备和专用板卡
- 树内默认生成 Ext3 根文件系统镜像（带日志，ext2 兼容回退）；FAT32 支持也在更大的栈中
- 四个 GPU 目标上的真实 GPU 加速 —— Broadcom VideoCore VI（Pi 4/CM4）和 VII（Pi 5）、Qualcomm Adreno 690 和 NVIDIA GA10B（Ampere）—— 统一在标准 GLES2/EGL、Vulkan、OpenCL 和 CUDA 兼容（KUDA）API 之后
- AArch64 上 `ET_DYN` 插件 `.so` 对象的运行时动态加载（`dlopen`），内核强制 W^X，POSIX `<dlfcn.h>` API
- KUDA 之上、CPython 3.12 移植上的 PyTorch 兼容推理子集（`torch` + `torch.nn`、npz save/load）—— 微内核上可以 `import torch`
- torch 子集之上的 vLLM 兼容服务子集（`projects/vLLM`）—— 微内核上可以 `from vllm import LLM`，并运行 OpenAI 兼容 HTTP 服务器（SSE 流式）

## 目录结构

```text
ewokos/
├── README.md
├── LICENSE
├── kernel/
│   ├── dev/                  # 通用内核设备头文件
│   ├── kernel/               # 内核核心：proc、IPC、VM、调度器、syscall
│   ├── lib/                  # 内核侧辅助库和 ext2/ext3 读取器
│   ├── loadinit/             # 早期用户空间加载辅助
│   └── platform/             # ARM、AArch64、RISC-V、x86 架构代码
├── system/
│   ├── basic/                # 基础用户空间、shell、核心服务、libc 组件
│   ├── gui/                  # 显示、图形、字体、音频/图像辅助
│   ├── network/              # 网络工具、守护进程和相关库
│   ├── platform/             # 用户空间平台构建规则
│   └── xwin/                 # 类 X 窗口系统、库、应用和窗口管理器
├── porting.qemu/
│   ├── kernel/               # 推荐的 QEMU virt 内核目标
│   └── system/               # 推荐的 QEMU virt rootfs 目标
├── hardwares/
│   ├── clockwork/            # Clockwork Pi PicoCalc 目标
│   ├── lego.ev3/             # LEGO Mindstorms EV3 移植
│   ├── miyoo/                # Miyoo 掌机移植
│   ├── nvidia/               # NVIDIA Jetson Orin Nano 移植（GA10B GPU）
│   ├── orangepi/             # Orange Pi 移植
│   ├── powkiddy/             # PowKiddy RK3128 目标
│   ├── qcom/                 # Qualcomm 8gen3 移植（Adreno 690 GPU + Hexagon NPU）
│   ├── raspi5/               # Raspberry Pi 5 移植及附件
│   ├── raspix/               # Raspberry Pi 家族移植和大量 overlay
│   ├── qemu.riscv/           # QEMU RISC-V virt 目标
│   ├── x86/                  # x86 PC 风格目标
│   └── zhihe/a210/           # 知合 A210 RV64 板级支持
├── projects/                 # 较大的独立项目：browser、camera、cube、
                              # ereader、games、git、imgui、kllm、kuda、llm、macemu、
                              # minivmac、nesemu、nx11、opencl、opengl、PyTorch、
                              # re3、saver、sdl2、video、vLLM、vulkan
└── devtools/                 # 原生 GNU 工具链移植：make、binutils、gcc/g++
                              # 在 EwokOS 内部运行（用 `make dev` 构建）
```

### 关键源码目录

- `kernel/kernel/src/`：调度器、进程模型、IPC、MMU、IRQ、信号量、信号、syscall 分发
- `kernel/platform/`：架构特定的启动、中断和 MMU 代码
- `system/basic/sys/`：`init`、`core`、`vfsd` 和 rootfs/文件系统守护进程
- `system/basic/bin/`：shell 和命令行工具
- `system/gui/`：显示栈、图形库、字体和图像支持
- `system/xwin/`：X 客户端库、输入辅助、窗口管理器和桌面应用
- `system/network/`：网络命令、库和守护进程
- `hardwares/*/kernel/`：板级支持包和按目标的启动逻辑
- `hardwares/*/system/`：按目标的 rootfs 打包、驱动、配置和 init 脚本
- `hardwares/*/3rd/`：板卡 overlay 和第三方设备集成

## 支持的架构

| 架构 | 工具链前缀 | 说明 |
|-------------|-------------|-------|
| ARM32 | `arm-none-eabi-` | 多个经典 ARM 和嵌入式目标使用 |
| AArch64 | `aarch64-none-elf-` | `porting.qemu`、Raspberry Pi 5 及现代 ARM64 移植使用 |
| RISC-V 64 | `riscv64-unknown-elf-` | `hardwares/qemu.riscv/` 和 `hardwares/zhihe/a210/` 使用 |
| x86 / x86_64 | 目标特定工具链流程 | 在专门的 `hardwares/x86/` 移植中实现 |

## 目标支持矩阵

以下支持情况基于当前 checkout 中的源码树和构建配方。硬件验证深度因板卡而异。

| 目标路径 | 架构 | 典型用途 | 当前支持程度 | 说明 |
|------------|--------------|-------------|-----------------------|-------|
| `porting.qemu/` | ARM32 / AArch64 | QEMU bring-up 与开发 | 推荐，最完整 | SMP、ext3 rootfs、VirtIO block/net/input/sound、9P 宿主共享 |
| `hardwares/raspix/` | ARM 家族 | Raspberry Pi 家族 | 强，板卡导向 | `3rd/` 下丰富的附加生态、Wi-Fi、摄像头、音频、LCD/触摸 overlay |
| `hardwares/raspi5/` | AArch64 | Raspberry Pi 5 | 活跃且持续推进 | WLAN、USB host、蓝牙 HID（键盘/鼠标/手柄）、风扇控制、NVMe FS 守护进程、LCD HAT 集成；VideoCore VII GPU 2D/3D + KUDA 跑 kudacc 编译的 V3D 计算（`ops.v3d`，已板级验证）；见[跑分指南](docs/benchmark/raspi5-kuda-step-by-step.zh.md) |
| `hardwares/qcom/8gen3/` | AArch64 | Radxa Dragon QCOM8GEN3（SC8280XP / 8cx Gen3） | 活跃硬件移植 | Adreno 690 GPU（GLES/Vulkan/OpenCL/KUDA）、Hexagon NPU、UEFI + PXE 启动、NVMe ext3 rootfs、WLAN/BT/USB |
| `hardwares/nvidia/orin.nano/` | AArch64 | NVIDIA Jetson Orin Nano（Tegra234） | Bring-up 移植 | GA10B GPU（安全启动 + 计算 + 3D 已板卡验证）、UEFI loader、ramfs 救援 shell、以太网、BPMP/PCIe/I2C/GPIO/SDHCI/xHCI 基础 |
| `hardwares/apple/m4/` | AArch64 | Apple Mac mini M4（AGX G16G，Apple9） | 活跃硬件移植 | UEFI → ANS2 NVMe ext3 rootfs、10 核 SMP、HDMI + Type-C DP 5120×2160@60 HiDPI 桌面、AGX 2D/3D + KUDA/kudacc `ops.m4`（板测 LLM 解码 204–206 tok/s）、BCM4388 Wi-Fi/BT、DWC3 USB host、音频、H.264/HEVC/VP9 解码 |
| `hardwares/x86/` | x86 / x86_64 | PC 风格 QEMU 目标 | 强 | 完整的机器本地内核与系统配方，含 GUI/X 栈 |
| `hardwares/qemu.riscv/` | RISC-V 64 | QEMU RISC-V virt | 内核与桌面 bring-up 良好 | 基础、GUI 和 X 流程齐备；网络集成比 `porting.qemu` 轻 |
| `hardwares/spacemit/k3/` | RISC-V 64 | SpacemiT K3（8× X100 + 8× A100） | 已在硬件上点亮 | 16 核 HMP；KUDA + kudacc 编译的 CUDA（RV64GCV/IME2 `.rvk`）跑在 A100 核上，`k3_rvk_check` 算子套件，GGUF LLM 推理；见[快速上手](hardwares/spacemit/k3/docs/QUICKSTART.zh.md) |
| `hardwares/zhihe/a210/` | RISC-V 64 | 知合 A210，CPU RVV 推理 | 串口和计算适配 | 提供 UART4 和 TORQ-Tile。实板通过自检，Llama 3.2 1B 成功生成 96 个 token。 |
| `hardwares/miyoo/` | ARM32 | 掌机目标 | 活跃移植 | 音频、图形、存储的定制驱动和掌机特定设置 |
| `hardwares/orangepi/` | ARM / AArch64 家族 | Orange Pi 板卡工作 | 树内移植 | 内核、系统和板卡打包文件齐备 |
| `hardwares/lego.ev3/` | ARM32 | LEGO Mindstorms EV3 | 树内移植 | 含 EV3 特定驱动和打包流程 |
| `hardwares/powkiddy/rk3128/` | ARM32 | RK3128 目标 | 树内移植 | 内核和系统配方齐备 |
| `hardwares/clockwork/picocalc/` | ARM 目标 | Clockwork Pi PicoCalc | 专用目标 | 独立板卡包，定制内核/系统设置 |
| `hardwares/raspix/3rd/clockwork/uconsole/` | 控制台/显示环境 | Clockwork uConsole 支持文件 | 专用支持树 | 聚焦设备/显示和板卡支持资产的 `raspix` overlay |

## 板卡与外设支持

源码树中已包含大量板级和外设工作。

### 存储与文件系统

- Ext3 根文件系统镜像生成是默认构建流程，带日志保证崩溃安全；无日志的卡以 ext2 兼容模式服务
- 内核 boot loader 可直接读取 ext2/ext3/ext4 加载 init
- FAT32 支持也已移植进栈中
- 多个机器 BSP 支持 SD 和 MMC，近期有写路径提速（更快的 Raspberry Pi SD 传输、移除逐次写入校验）
- Raspberry Pi 5 的系统驱动中包含 `nvmefsd`

### 显示与输入

- 基于 framebuffer 的显示栈
- 类 X 桌面窗口系统
- 多显示工作正在持续落地
- QEMU 和 x86 风格目标上的 USB 键盘鼠标支持
- Raspberry Pi 目标上通过统一 `btd` 守护进程支持蓝牙键盘、鼠标和手柄：经典 BR/EDR HID 和 BLE HOGP 链路均支持，配对/绑定持久化（`/etc/bt/bt.json`），多个经典与 LE 会话并存，按链路合成释放事件确保掉线设备不会留下卡住的按键。报告由 `hid_keybd`、`hid_moused` 和 `hid_joystickd` 重新发布并接入标准 X 输入栈（`xim_none`/`xmouse`），蓝牙设备与 USB 设备走同一条链路
- Raspberry Pi 附加树下的触摸控制器集成，如 `gt911` 和 `xpt2046`
- 大量面向 Raspberry Pi 板卡的 LCD HAT 和 Waveshare 风格 overlay 树

### 网络

- 用户空间网络栈和守护进程
- `ssh`、`scp`、`ping`、`host`、`telnet`、`https_test` 和 `ws_test`
- `sshd`、`telnetd`、`httpd`、`lighttpd`（wolfSSL TLS Web 服务器，带实时 Web 控制台，`projects/lighttpd`）和机器特定网络驱动
- Raspberry Pi WLAN 工作，Broadcom 相关源码位于 `hardwares/raspix/` 和 `hardwares/raspi5/`

### 图形与桌面

- Framebuffer 渲染、2D 辅助、字体、PNG/JPEG/GIF/SVG/TGA 支持
- 架构加速的图形路径，包括 ARM、AArch64 和 x86 的缩放与旋转（`graph_rotate_to_arch`）
- C 和 C++ 两种形式的 X 客户端库
- 桌面应用位于 `system/xwin/apps/`：`xterm`、`xfinder`（文件管理器）、`xapps`（应用网格），以及 macOS 风格的统一设置应用 `setup`（Wi-Fi / 蓝牙 / 外观 / 窗口管理器 / 终端面板），设置按用户持久化到 `~/.setup/`；旧的 `xwifi`、`xbt`、`xtheme`、`xwm_theme` 已并入其中
- 工具与演示类应用归入 `system/xwin/apps/utils/`（`xread`、`ximg`、`xlog`、`xeyes`、`xcores`、`xprocs` 等）；`calculator`、`clock`、`calendar`、`SndPlayer` 位于 `projects/apps`，`cards`/`mine` 游戏位于 `projects/games`
- `system/xwin/xwm/` 下的备选窗口管理器（默认 `opencde`，复刻 SGI IRIX 4Dwm Motif 装饰风格；另有 `ewokwm`、`misawm`、`openlook`）
- 软件 **OpenGL ES 2.0 / EGL** 栈（`opengl`），带片上 GLSL 编译器，在 Raspberry Pi 5（VideoCore VII）、Raspberry Pi 4/CM4（VideoCore VI，`raspix`）、Qualcomm 8gen3（Adreno 690）和 Jetson Orin Nano（GA10B）上有真实 GPU 卸载 —— 见 [3D 图形与 OpenGL](#3d-图形与-opengl)
- **Vulkan 1.0**（`vulkan`）和 **OpenCL 1.2**（`opencl`）栈，含 CPU + GPU 设备，以及 **KUDA**（`kuda`），一个 CUDA 驱动 API 兼容的计算层 —— 见 [GPU 计算：Vulkan、OpenCL 与 KUDA](#gpu-计算vulkanopencl-与-kuda)

### 3D 图形与 OpenGL

`projects/opengl` 树提供真实的 **OpenGL ES 2.0 / EGL** 栈，无需宿主 GPU 驱动即可在 EwokOS 上运行。应用编写标准 GLES2/EGL 代码 —— `<GLES2/gl2.h>` + `<EGL/egl.h>`、`glCreateShader`/`glDrawArrays`/`eglSwapBuffers` —— 完全不直接接触后端：

- **`gles`**（`libs/gles`）—— 标准 API 前端，构建为 **`libGLESv2.a` + `libEGL.a`**，附带常见的 `GLES2`/`GLES3`/`EGL`/`KHR` 头文件。它在 `portablegl` 之上叠加一个 CPU GLSL ES 解释器（`src/glsl`）和一个引擎适配层（`src/engine/pgl_engine.c`）。应用只链接 `-lEGL -lGLESv2`（加上 `glcommon` 和系统 X/graph 库）；`portablegl` 和机器的 GPU 编译器后端作为私有中间产物合并进 `libGLESv2.a`，对外不可见。
- **`portablegl`**（`libs/gles/portablegl`）—— 一个小而自包含的 OpenGL ES 2.x 风格光栅化器（顶点/片元着色器、VBO、纹理、深度测试），渲染到 EwokOS framebuffer。它是 GLES API 背后的引擎。
- **`glcommon`**（`libs/glcommon`）—— 应用共享的数学和 GL 辅助工具。
- **`pglcompiler`**（`libs/gles/pglcompiler`）—— 所有 GPU 能力机器共享的 vendored **mesa GLSL → NIR 前端**（上游 pin 见 `VENDORED.txt`）。每台机器通过其 `system/make.inc` 中的 `PGL_G3D_COMPILER_DIR` 选择自己的后端：
  - **`v3dcompiler`**（`hardwares/raspi5/system/libs/v3dcompiler`）—— mesa Broadcom V3D 后端：GLSL ES 3.10 → NIR → VIR → **V3D 7.1 QPU** 代码，在设备上编译。
  - **`v3dcompiler`**（`hardwares/raspix/system/libs/v3dcompiler`）—— 同一 mesa Broadcom 后端，面向 **V3D 4.2**（Pi 4/CM4，VideoCore VI）构建。共享的 `raspix` 镜像在 init 时查询实际 V3D 版本，在不支持的硅片上回退到 CPU/NEON 光栅化器（Pi 3 的 V3D 2.1 没有 CSD 计算；Pi 5 板卡使用 `raspi5` 镜像）。
  - **`adrenocompiler`**（`hardwares/qcom/8gen3/system/libs/adrenocompiler`）—— mesa freedreno/**ir3** 后端，面向 **Adreno 690**（a6xx，SC8280XP），包含 gallium 驱动通常执行的计算 NIR lowering。
  - **`nvcompiler`**（`hardwares/nvidia/orin.nano/system/libs/nvcompiler`）—— 手写的纯 C **NIR → sm_87 SASS** 后端，面向 **GA10B**（Ampere）：SASS 编码器 + 寄存器分配器 + 结构化控制流，合成为 cubin 并通过 GPU 的 QMD 路径 launch。已对照 nvcc 13.5 sm_87 输出做位精确验证，并在宿主上通过差分 warp 模拟器 oracle 验证。

在大多数目标上，GLES 调用完全在 CPU 上光栅化（`portablegl`，可用时带 NEON 加速，由 `gles/src/glsl` 中的解释器驱动）。在有 GPU 能力的机器上，*同一个*应用二进制额外把几何卸载到真实 GPU —— 引擎适配层按 draw 选择 CPU 或 GPU，应用侧无需任何改动：

| 机器 | GPU | 着色器路径 | Dispatch 路径 |
|---------|-----|-------------|---------------|
| `hardwares/raspi5/` | VideoCore VII（V3D 7.1，12 QPU） | mesa GLSL → NIR → VIR → QPU | 经 `g2dd` 的 CSD 计算着色器 |
| `hardwares/raspix/`（Pi 4/CM4） | VideoCore VI（V3D 4.2） | mesa GLSL → NIR → VIR → QPU | 经 `g2dd` 的 CSD 计算着色器 |
| `hardwares/qcom/8gen3/` | Adreno 690（a6xx） | mesa GLSL → NIR → ir3 | 经 `g2dd` 的 Adreno CP ring / IB 提交 |
| `hardwares/nvidia/orin.nano/` | GA10B（Ampere，8 SM，sm_87） | 手写 NIR → SASS → cubin | GR 计算通道上的 QMD launch |

由于 V3D 7.1 的 binner 在 BCM2712 上无法光栅化真实图元，`opengl` 在由 vendored mesa 编译器编译的 **CSD 计算着色器**中完成几何变换、光照和光栅化，通过 `g2dd` 守护进程 dispatch（`pgl_g3d → g2dclient → g2dd → bsp_g3d → vc_pgl3d`）；Adreno 和 GA10B 路径在各自硅片上使用同样的两遍计算光栅化器形态。GPU 路径由 `PGL_G3D=yes` 门控，四台机器的 `system/make.inc` 均导出该变量；其两遍计算光栅化器（一遍逐顶点变换加一遍每三角形单 lane 光栅化）在 `teapot` 等场景上快于 CPU 光栅化器。在 Orin Nano 上，真实的 `ocean` 着色器在板上编译（约 0.1 秒），并通过 GA10B 以 18–23 fps 渲染 3840×2160 全屏。窗口缩放时 GPU 也保持启用 —— 卸载 framebuffer 以只增长的几何余量分配，拖动缩放收敛为少数几次真实重分配而非每事件一次，不会耗尽内核的连续共享内存池（否则会把应用悄悄锁回 CPU）。

`opengl` 应用（`teapot`、`gears`、`3ddemo`、`matrix`、`Fireworks`、`imgui_demo`）和 `shadertoy` 风格的全屏计算 demo 通过同一个 GLES2/EGL 前端同时检验两条路径。机器编译器后端在设备上运行之前先在宿主上验证 —— 例如 `nvcompiler` 差分 oracle（`tests/host/Makefile.host`，一个对照 NIR 参考解释器和 nvdisasm 校验的 sm_87 warp 模拟器）和 Adreno 着色器宿主构建（`adrenocompiler/tests`）。

完整的按平台 GPU 故事（VideoCore IV/VI/VII、Adreno 690、GA10B）见 wiki 章节 [27 主流平台 GPU 支持](docs/wiki/27-gpu.zh.md)。

### GPU 计算：Vulkan、OpenCL 与 KUDA

除 GLES 外，`projects/` 还提供三个标准 API 的计算/图形栈。这些计算栈提供与设备无关的 API。各目标按构建配置使用相应的软件后端或板级后端。

#### Vulkan（`projects/vulkan`）

一个 **Vulkan 1.0** API 栈（`libvulkan.a` + Khronos `vulkan/` 头文件）。SPIR-V 模块在 `vkCreateShaderModule` 时解析并校验一次；软件设备解释执行，GPU 后端把受支持的子集转译为 GLSL ES 3.10 计算着色器，用机器的片上编译器（`pglcompiler` + 后端）编译，并通过 `g2dd` CL verb dispatch（`bsp_cl` → Raspberry Pi 5 上的 V3D CSD、8gen3 上的 Adreno CP）。图形 draw 走一个生成的两遍几何光栅化器，像素级精确复现 CPU 光栅化器。GPU 子集之外的内容**被拒绝，绝不误编译**，透明地在 CPU 上运行；编译产物跨 launch 缓存。应用：`vkteapot`、`vkmatrix`、`vkfonts` 和 `vkolddisp`（接到 `/bin/shell` 的复古 CRT 终端）；CLI 工具：`vkinfo`、`vktest`。

#### OpenCL（`projects/opencl`）

一个 **OpenCL 1.2** API 栈（`libOpenCL.a` + `CL/` 头文件），暴露两个设备：运行软件 OpenCL-C 子集 VM 的 CPU 设备，以及在 `bsp_cl` 报告硬件支持的机器上的 GPU 设备。GPU 后端把解析后的 OpenCL-C AST 转译为 GLSL ES 3.10 计算（`clc_to_glsl`），在设备上编译，并把每个 NDRange 作为一次 dispatch 跑在 `g2dd` CL 路径上；GPU 子集之外的内核回退到 CPU 设备。工具与 demo：`clinfo`、`cltest`、`vector_add`、`saxpy`、`matmul`。

#### KUDA（`projects/kuda`）—— CUDA 兼容驱动 API

**KUDA** 是兼容 CUDA 驱动 API 的计算层：函数名使用 `ku*` 前缀、枚举使用 `KU_*`，而类型（`CUresult`、`CUcontext`、`CUmodule`、`CUstream`……）、错误码和 `_v2` 别名遵循 NVIDIA 驱动 API，因此 CUDA 驱动 API 源码只需重命名 API 前缀即可编译。已实现范围（M0）覆盖 init/device/context、**后端支持格式的模块加载**、函数属性、设备内存管理、内核 launch、stream/event 和 occupancy API；PTX JIT（请用自研 `kudacc` 或 `nvcc -cubin` 离线编译）、array/texture、图形互操作、统一内存和 IPC 不在范围内。**CUDA graph 已实现**：完整的 `cuGraph*` driver API 面加流捕获，含显式建图、参数快照、拒环与实例化；所有随附 BSP 都填齐 graph 回调（GA10B 一次门铃，其余有序回放），核心对任何无 graph 路径的后端仍诚实返回 `KUDA_ERROR_NOT_SUPPORTED`（见 [wiki 32](docs/wiki/32-kuda-graph.zh.md)）。

库分为机器无关核心和按机器的 BSP 后端：

- **`libkuda.a`**（`projects/kuda/libs/kuda`）—— 句柄校验、对象生命周期、launch 参数打包、stream/event/occupancy，并在纯核心构建中提供 **CPU 模拟后端**，运行受支持的模块。
- **`libkudabsp.a`**（按机器，位于 `hardwares/<vendor>/<hw>/system/libs/kuda`）—— 二进制镜像解析、设备模型和硬件后端。在 **Adreno 690**（`hardwares/qcom/8gen3`）上，模块是预编译的 GLSL 计算算子镜像（`ops.q8b`，由宿主工具从 `.comp` 着色器经 ir3 编译器生成）；launch 走 `g2dd` CL 路径，带**延迟批处理**（小 launch 共享一次驱动往返）、**链式 IB 提交**（每批一次 doorbell + 一次 fence）和 **ring 排队**，使用池化的 DMA/shm 设备内存。该算子层驱动片上量化 LLM 推理（Q4_K GEMV）：板卡实测 Llama-3.2-1B Q4_K_M **约 50 tok/s**、Qwen3-4B Q4_K_M **约 15.6 tok/s**（见 `hardwares/qcom/8gen3/docs/q8b-kuda-gemv-optimization.md` 和 `q8b-kuda-test-flow.md`）。
- 在 **Jetson Orin Nano** 上，`ga10b` 驱动消费自研 `kudacc` 编译器（或 `nvcc`）产出的 **sm_87 cubin**，通过 GR 计算通道上的 QMD launch（完整 ACR/GSP 安全启动链、PMU RTOS、FECS/GPCCS 上下文切换和 `vectorAdd` cubin launch 均已板卡验证）；cubin 解析器和 QMD 构建器与 `projects/kuda` 共享。KUDA BSP（`hardwares/nvidia/orin.nano/system/libs/kuda`）把该驱动包装进标准后端虚表，包括 graph 回调：实例化为每个节点预构建 QMD 模板，graph exec 以一次门铃回放整个批次。见 `hardwares/nvidia/orin.nano/docs/ga10b-3d-handover.md`。
- 在 **知合 A210**（`hardwares/zhihe/a210`）上，TORQ 后端把 `.torq` 模块中的算子绑定到 TORQ-Tile 微内核和配套 RVV 实现。用户态 RVV 可用时才注册计算设备。Q4_K/Q6_K GEMV 会在运行时将激活量化为 INT8，可能改变 logits。[A210 接入指南](docs/a210/README.md)。
- 在 **SpacemiT K3**（`hardwares/spacemit/k3`）上，KUDA BSP 把 **kudacc 编译的 `.rvk`/`.kfatbin` 模块**（RV64+RVV PIC 镜像，ABI v5 `hw_caps` 探测 IME2，配旧 BSP 时回退纯 RVV）加载到 8× A100 AI 核上，配合 FDT 发现的 TCM 与 IME2 权重 tile 缓存；`k3_rvk_check` 在板上验证算子集，`projects/llm` 已在同一批镜像上跑 GGUF 推理。[K3 快速上手](hardwares/spacemit/k3/docs/QUICKSTART.zh.md)。
- 在 **Raspberry Pi 5**（`hardwares/raspi5`）上，KUDA BSP 加载 **kudacc 编译的 `ops.v3d` 镜像**（V3D 7.1 QPU 计算，`KVD7` 格式），以 CSD 控制列表派发到 VideoCore VII：声明式设备模型（256 线程/块、4 个 SSBO binding）、`v3d_grid_stride` kernel 的 grid 塌缩到 24 个常驻 workgroup、物理连续的设备内存池，graph 回放走同一发射路径。已在 Pi 5 上板级验证：`kuda_vec_add` 流式约 8.99 GB/s，`llm --selftest` 在 14 个模型家族上 **0 FAIL / 504 PASS**，引擎侧 Q6_K 212 字节 pad 重排把 q6k 整字加载核从 0.43 提到 1.06 GB/s 后，小型合成模型量化解码约 15.5 tok/s（decode +38%；`LLM_Q6PAD=0` 可回退）（[跑分指南](docs/benchmark/raspi5-kuda-step-by-step.zh.md)）。
- 在 **Apple Mac mini M4**（`hardwares/apple/m4`）上，KUDA BSP 搭乘 GUI 守护进程的 g2dd 通道（AGX 自启动起由 `g2dd` 持有）：kudacc 编译的 **70 核 `ops.m4`** 镜像中的 kernel 懒注册进 AGX 动态着色器表，发射批进单次固件提交、最多链 195 个 job。已在 M4 上板级验证：`kuda_vec_add` CPU 孪生套件 PASS，`llm` 在小型合成模型上以逐位一致的 token id 解码，tg127 达 **204–206 tok/s**——经 split-K GEMV / 拆归约战役后相对未优化基线提升 7.2 倍（[跑分指南](docs/benchmark/apple-m4-kuda-step-by-step.zh.md)）。

实现详解（核心/BSP 划分、CPU 模拟器、`ops.q8b` 格式、launch 批处理和 LLM 算子集）见 wiki 章节 [28 KUDA：CUDA 兼容计算层](docs/wiki/28-kuda.zh.md)；CUDA 兼容 graph 特性有专章 [32 KUDA Graph：CUDA 兼容的发射编排](docs/wiki/32-kuda-graph.zh.md)。

**kudacc**（`projects/kudacc`）是为全部四个计算后端供料的自研 nvcc 兼容设备编译器：一份 CUDA 源码经自建 `kfe` 前端 → GLSL ES 3.10 + `kmeta` 元数据旁车 → 项目自有的 `nvcompiler` / `adrenocompiler` / `v3dcompiler` 着色器后端（RISC-V 则走 RV64/RVV C99 直接 codegen + `kudacc-rv` PIC 链接）→ 一个同时携带 sm_87 cubin、Adreno 镜像、V3D 7.1 `v3d` 镜像与 RV64+RVV `.rvk` 条目的 `kfatbin` 容器，加载时按后端 arch 选择 —— 全程不需要 `nvcc`、`ptxas` 或虚拟机。在[此前的 Orin Nano 真机对照（§8.130）](docs/benchmark/orin-nano-step-by-step.zh.md#orin-kudacc-prefill)中，优化 Q4_K、Q6_K 多列核后，Gemma-4-E4B-It 和 Qwen3-4B-Instruct-2507 的 128 token 预填充耗时比上一版 kudacc 分别降低 **13.20% 和 17.15%**，吞吐达到 **43.51 和 60.13 tok/s**，固定 nvcc 镜像则为 57.77 和 88.84 tok/s。用 `Count` 生成 1000 个 token 时，kudacc 解码达到 **17.91 和 27.54 tok/s**，分别领先 nvcc 4.53% 和 1.34%，正文均逐字节一致。在 raspi5 上，39 kernel 的 `ops.v3d` 子集镜像已**板级验证**（板上正确性套件、`llm --selftest` 0 FAIL / 504 PASS，经 grid 塌缩、q4k 整字加载/仿射因式分解与 q6k 212 字节 pad 重排优化战役后量化解码约 15.5 tok/s）；Adreno 一侧已通过加载器契约验证，设备数值对拍仍受硬件限制；RV 路径已经 QEMU 端到端验证（内置算子 + 57 个自定义 CUDA kernel，VLEN=1024/256 双档）并经 `k3_rvk_check` 在 K3 上板级验证，GGUF LLM 推理已跑在编译模块上。见 wiki 章节 [31 kudacc：全自研的跨平台 CUDA 编译器](docs/wiki/31-kudacc.zh.md)。

要端到端复现板卡实测数字（构建 → 制作 SD 卡 → 上板启动 → 跑模型 → 对照预期结果），请按手把手跑分指南操作：[Q8B（高通 8gen3，Adreno 690）KUDA 跑分](docs/benchmark/q8b-kuda-step-by-step.zh.md)、[Orin Nano（GA10B）LLM 跑分](docs/benchmark/orin-nano-step-by-step.zh.md)、[raspi5（VideoCore VII，V3D 7.1）KUDA 跑分](docs/benchmark/raspi5-kuda-step-by-step.zh.md)、[Strix Halo（Radeon 8060S，gfx1151）LLM 跑分](docs/benchmark/amd-strix-halo-step-by-step.zh.md) 与 [Apple M4（AGX G16G）KUDA 跑分](docs/benchmark/apple-m4-kuda-step-by-step.zh.md)。

**封面网页：**[`docs/webpages/`](docs/webpages/index.html) 是数据驱动的封面站点 —— 双入口主页分别通往 EwokOS 截图画廊与上述 kuda/kudacc 平台全景（可深链 `#/kuda`）：五张板卡卡片、编译/加载管线、工具集与进行中列表全部在加载时从单一可编辑的 [`data.js`](docs/webpages/data.js) 动态渲染（不是一张定死的大图），在线时还会实时显示 GitHub 仓库状态；更新全景图只需改这一个数据文件。通过 GitHub Pages 发布的方式：在仓库 **Settings → Pages → Build and deployment → Deploy from a branch** 中选择 `master` 分支的 `/docs` 目录，页面即发布到 `https://misazhu.github.io/ewokos/webpages/`。本地预览可运行 `python3 -m http.server -d docs/webpages` 后打开 `http://localhost:8000`。

#### PyTorch（`projects/PyTorch`）—— KUDA 上的 torch 兼容推理

**重大节点：** 推理优先的 PyTorch 兼容 `torch` 子集跑在 CPython 3.12 移植上：`libtorch.a` C 核心（tensor 生命周期/视图、CPU 算子、KUDA 胶水、算子→kernel dispatch）、静态 `_torch` CPython builtin，以及带 `nn.Module`、`state_dict` 与 npz `save`/`load` 的纯 Python `torch`/`torch.nn`/`torch.nn.functional` 包。算子经 KUDA dispatch —— 与端侧 LLM decode 背后是同一族算子 —— 覆盖集之外显式回退 CPU；无 autograd，float32/int64 计算外加仅权重的 Q4_K/Q6_K 量化 blob。经 83 断言 C 自测、23 用例 guest unittest 套件（`/data/test/pytorch`）与固定权重 MLP demo 在 `cpu` 与 `kuda` 双设备 PASS 验证。见 wiki 章节 [29 KUDA 上的 PyTorch](docs/wiki/29-pytorch.zh.md) 与 `projects/PyTorch/README.md`。

#### vLLM（`projects/vLLM`）—— KUDA 上的 vLLM 兼容推理服务

**重大节点：** vLLM 兼容的推理*与服务*栈跑在 CPython 3.12 移植上：离线 `LLM`/`SamplingParams` API、带 paged KV 块（引用计数物理块、并行采样 copy-on-write fork、可选前缀缓存）的 continuous-batching `LLMEngine`、GGUF / HuggingFace safetensors / npz 模型加载，以及 OpenAI 兼容 HTTP 服务器（`GET /v1/models`、`POST /v1/completions`、`POST /v1/chat/completions`，`"stream": true` SSE）。引擎、调度器、采样器与协议都是 torch 子集之上的纯 Python；Q4_K/Q6_K 投影保持量化并 dispatch 到 KUDA `q4k_gemv`/`q6k_gemv` 内核。以 `python3 -m vllm.entrypoints.openai.api_server` 启动（EwokOS 只 exec ELF，模块形式即入口 —— 与上游 vLLM 完全一致）。经 67 项宿主/guest 引擎测试、驱动真实子进程服务器的 13 项 OpenAI 协议检查，以及 QEMU user-net hostfwd 宿主→guest 服务验证。见 wiki 章节 [30 KUDA 上的 vLLM](docs/wiki/30-vllm.zh.md) 与 `projects/vLLM/README.md`。

### 额外软件

- `projects/` 容纳较大的独立项目：web 浏览器、`ereader` TXT/PDF 阅读器、`macemu` 和 `minivmac` Macintosh 模拟器、`nesemu`、`re3`、`opengl` / `vulkan` / `opencl` / `kuda` GPU 栈、`sdl2`、`imgui`、`nx11`、`games`、`git`、`lighttpd`、`camera`、`cube`、`kllm`、`llm`、`PyTorch`、`vLLM`、`video` 和 `saver`
- `hardwares/qcom/8gen3/system/bin/nputest/` 提供 QCOM8GEN3 原生 HTP 测试窗口和 `npudemo` CLI，附带模型资源
- 部分安装依赖本地 checkout 的子模块

## 项目组件

### 内核

`kernel/` 下的内核源码包括：

- 进程调度器和就绪队列
- IPC、内核事件队列和信号量处理
- 信号投递和 syscall 分发
- MMU、DMA、共享内存和内核分配器
- SMP 相关支持
- 架构特定的启动和中断处理

### 基础用户空间

`system/basic/` 下的基础系统包括：

- Shell、登录流程和标准命令行工具
- 核心服务，如 `init`、`core` 和 `vfsd`
- 文件系统辅助和 rootfs 守护进程
- 基础 libc 和工具库（见 [C 库、标准与内置库](#c-库标准与内置库)）

### GUI 与 X 栈

图形栈分布在 `system/gui/` 和 `system/xwin/`：

- 显示、字体、graph 和音频/图像支持库
- X 客户端库和输入辅助
- 桌面应用和窗口管理器
- 机器特定的显示配置和 init 脚本

### 网络栈

`system/network/` 下的网络树提供：

- 交互工具，如 `ssh`、`scp`、`ping` 和 `host`
- 网络守护进程，如 `sshd`
- 通过机器特定系统树接入的额外服务和驱动

## C 库、标准与内置库

EwokOS 自带 C 库 `libewoksys`，不依赖宿主 libc。它提供 ISO C 标准头文件加类 POSIX API 子集，叠加在交叉工具链运行时（`newlib` + `libgloss`）之上，数学用 `openlibm`，ARM32 上的软件浮点用 `softfloat`。

默认链接组按架构声明在 `system/platform/<arch>/make.rule`：

```make
# AArch64 / x86
EWOK_LIBC = --start-group -lewoksys -lc -lgloss --end-group
# ARM32 额外链接软件浮点运行时
EWOK_LIBC = --start-group -lewoksys -lc -lgloss -lsoftfloat --end-group $(LIBGCC)
```

### libc 源码布局

- `system/basic/libc/libewoksys/` —— 原生 EwokOS C 库：标准头文件、类 POSIX 实现，以及 EwokOS 系统 API（IPC、VFS、设备、共享内存、进程、日志）
- `system/basic/libc/libgloss/` —— 工具链 syscall 胶水（`_open`、`_close`、`_read`、`_write`、`_lseek`、`_stat`、`_fstat`、`_sbrk`、`_kill`、`_fork`、`_wait`、`_getpid`、`_gettimeofday`、`_isatty`……）
- `system/basic/libc/softfloat/` —— ARM32 使用的软件浮点 / `aeabi` 运行时辅助（`-mfloat-abi=softfp`）

### 支持的标准

**ISO C（C90/C99 子集）** —— 由 `libewoksys` 头文件提供：
`<stdio.h>`、`<stdlib.h>`、`<string.h>`、`<strings.h>`、`<ctype.h>`、`<math.h>`、`<assert.h>`、`<errno.h>`、`<setjmp.h>`、`<time.h>`、`<float.h>`、`<inttypes.h>`、`<stdarg.h>`、`<stddef.h>`、`<wchar.h>`、`<malloc.h>`。

**类 POSIX API** —— 面向嵌入式和系统编程的实用子集：

| 领域 | 头文件 | 代表性 API |
|------|---------|---------------------|
| 进程与文件 | `<unistd.h>`、`<fcntl.h>`、`<dirent.h>`、`<sys/stat.h>`、`<sys/wait.h>` | fork/exec 家族、`getpid`/`getuid`/`getgid`、`dup`/`dup2`/`dup3`、`pipe`、`getcwd`/`chdir`、`fsync`、`truncate`/`ftruncate`、`sysconf`、`daemon`、`wait` |
| 内存 | `<sys/mman.h>`、`<malloc.h>` | 带 `PROT_*` / `MAP_*` 标志的 `mmap`/`munmap` |
| 信号 | `<signal.h>` | 信号处理器和投递 |
| 线程 | `<pthread.h>`、`<semaphore.h>` | 互斥锁、条件变量、读写锁、屏障、key、`pthread_once`、属性、cancel/detach/join、POSIX 信号量 |
| 终端、I/O 多路复用与调度 | `<termios.h>`、`<sched.h>`、`<poll.h>`、`<sys/select.h>` | termios 控制、`poll`/`select` 就绪通知、`sched_yield` |
| 共享内存与 IPC | `<sys/shm.h>`、`<sys/ipc.h>` | `shmget`/`shmat`/`shmdt`/`shmctl` |
| 系统信息与 scatter/gather I/O | `<sys/ioctl.h>`、`<sys/uio.h>`、`<sys/utsname.h>`、`<sys/resource.h>`、`<sys/statvfs.h>`、`<sys/time.h>`、`<sys/times.h>` | `ioctl`、`readv`/`writev`、`uname`、资源/`statvfs` 查询、日历时间 |
| 杂项工具 | `<getopt.h>`、`<glob.h>`、`<fnmatch.h>`、`<libgen.h>`、`<err.h>` | 参数解析、globbing、模式匹配、路径辅助 |
| 动态加载 | `<dlfcn.h>`、`<dl/dl.h>` | `dlopen`/`dlsym`/`dlclose`/`dlerror`/`dladdr`，加 EwokOS 宿主 ABI 扩展 `dl_host_publish`/`dl_host_lookup`/`dl_host_abi_version`（AArch64） |

**BSD Sockets** —— 通过 `socket` 库（`system/network/libs/socket`）：
`<sys/socket.h>`、`<netinet/in.h>`、`<arpa/inet.h>`、`<netinet/if_ether.h>`、`<netinet/ether.h>`，含 `socket`、`bind`、`listen`、`accept`、`connect`、`send`/`recv`、`sendmsg`/`recvmsg`、`shutdown`、`socketpair`、`getsockname`/`getpeername`、`gethostbyname`，以及 `inet_addr`/`inet_ntoa`/`inet_pton`/`inet_ntop`。

**C++** —— `libcxx`（C++ 运行时支持）加 `libewokstl`，一个轻量 STL 子集：
`string`/`wstring`、`vector`、`list`、`deque`、`queue`、`stack`、`set`、`map`、`unordered_set`、`unordered_map`、`algorithm`、`iterator`、`functional`、`memory`、`tuple`、`utility`、`iostream`/`sstream`/`fstream`，以及 header-only 的 `object++`（`UniObject`）辅助。

> libc 偏向紧凑、适合嵌入式的子集。少数宿主 libc 特性被有意省略或简化 —— 例如 `errno` 是单一全局变量、没有线程本地存储；`vprintf` 已提供，是对 `vfprintf(stdout, ...)` 的薄封装。

### 常用内置库

除 libc 外，源码树还构建一组按 `system/*/libs` 分组的静态库：

| 库 | 位置 | 用途 |
|---------|----------|---------|
| `ewoksys` | `system/basic/libc/libewoksys` | 原生 EwokOS 系统 API：IPC、VFS/vdevice、进程、共享内存、DMA、日志（`slog`/`klog`）、定时器、会话 |
| `openlibm` | `system/basic/libs/openlibm` | 数学库（`-lopenlibm`） |
| `zlib` | `system/basic/libs/zlib` | Deflate 压缩（`-lz`） |
| `tinyjson` | `system/basic/libs/tinyjson` | 极简 JSON 解析/构建 |
| `sd` / `ext2` / `ext3` / `fat32` | `system/basic/libs/*` | 存储和文件系统读写器 |
| `elf` | `system/basic/libs/elf` | ELF 解析/加载 |
| `dl` | `system/basic/libs/dl` | 运行时动态加载器：POSIX `dlopen`/`dlsym`/`dlclose` 加生成的宿主 ABI 导出表（`-ldl`） |
| `gpio` / `usb` | `system/basic/libs/*` | GPIO 和 USB 辅助库 |
| `socket` | `system/network/libs/socket` | BSD sockets 客户端 API |
| `wolfssl` | `system/network/libs/wolfssl` | TLS/SSL |
| `libwebsockets` | `system/network/libs/libwebsockets` | WebSocket 客户端/服务端 |
| `libtinyhttpsc` | `system/network/libs/libtinyhttpsc` | 极简 HTTPS 客户端 |
| `ntpc` | `system/network/libs/ntpc` | NTP 客户端 |
| `graph` / `g2dclient` | `system/gui/libs/*` | 2D framebuffer 图形和 2D 加速客户端 |
| `display` / `displayman` | `system/gui/libs/*` | 显示服务客户端库 |
| `font` / `freetype` / `libiconbuf` | `system/gui/libs/*` | 字体渲染（位图 + FreeType） |
| `libpng` / `libjpeg` / `libgif` / `libtga` / `libsvg` | `system/gui/libs/*` | 图像编解码 |
| `libogg` / `libvorbis` / `minimp3` | `system/gui/libs/*` | 音频编解码 |
| `textgrid` / `gterminal` | `system/gui/libs/*` | 文本网格和终端模拟 |
| `keyb` / `mouse` | `system/gui/libs/*` | 键盘和鼠标输入客户端 |
| `x` / `x++` / `widget++` | `system/xwin/libs/*` | 类 X 窗口系统客户端库（C、C++、widget 工具包） |

图形和窗口系统组也在 `make.rule` 中声明为 `EWOK_LIB_GRAPH` 和 `EWOK_LIB_X`，应用可以按组链接。

## 动态库支持（dlopen）

EwokOS 的所有程序都是静态链接的，因此没有 `ld.so`，也没有 ELF 解释器。运行时动态加载作为显式的**插件**机制提供：`dlopen()` 加载用 `-fPIC -shared` 构建的 `ET_DYN` 共享对象，针对宿主导出的 ABI 重定位，返回不透明句柄。已在 **AArch64**（`porting.qemu`）上实现并通过启动验证；强制 W^X 的内核匿名映射窗口只存在于 `#ifdef __aarch64__` 下，其他架构回退到堆模拟，没有按页权限。

三个部分协作：

- **内核**（`kernel/kernel/src/svc.c`、`kernel/kernel/src/mm/mmu.c`、`kernel/kernel/include/mm/mmu.h`）
  - `SYS_CACHE_SYNC` 把 D-cache 清到 PoU 并广播 I-cache 无效化，因为 EL0 无法自己执行 `dc civac` / `ic ivau`（`SCTLR_EL1.UCI` 保持清零）。没有它，刚拷贝的插件代码永远无法被取指。
  - `SYS_MMAP_ANON` / `SYS_MPROTECT` / `SYS_MUNMAP` 从每进程 256 MB 匿名窗口（`DL_WINDOW_*`，64 KB slot）分配，带真正的按页权限：插件 text 映射为只读可执行，data 映射为读写 —— 真正的 **W^X**。窗口在进程退出时释放，异常退出也包括在内（`proc_funeral`）。
- **`libdl`**（`system/basic/libs/dl`）—— 用户空间 ELF 动态加载器：`ET_DYN` 解析、必需的 `DT_HASH` 符号表、`R_AARCH64_RELATIVE`/`GLOB_DAT`/`JUMP_SLOT` 重定位、`DT_NEEDED` 依赖加载、`.init_array`/`.fini_array` 构造/析构顺序、引用计数、`dlerror` 和 `dladdr`。
- **宿主 ABI 表**（`system/basic/libs/dl/gen_export.sh`）—— 因为静态 `ET_EXEC` 没有 `.dynsym`（`--export-dynamic` 无效），宿主可导出面在构建期通过对 `EWOK_LIBC` 归档执行 `nm` 生成一张排序的、**强引用**的表（`__ewok_dl_abi[]`，约 730 个符号）。应用自有符号在运行时用 `dl_host_publish()` 添加。

libc 把 `mmap`/`mprotect`/`munmap`/`getpagesize` 路由到新 syscall，窗口不存在时回退到堆模拟。

### 使用方法

插件就是普通的 `-fPIC` 共享对象；宿主链接 `EWOK_LIB_DL`（`-ldl $(EWOK_LIBC)`），并把插件安装到 rootfs 的 `/lib`（加载器默认搜索路径为 `/lib:/usr/lib:/system/lib`）：

```c
#include <dlfcn.h>

void* h = dlopen("/lib/libdemo.so", RTLD_NOW);
int (*fn)(int) = (int (*)(int))dlsym(h, "demo_entry");
if(fn) fn(42);
dlclose(h);
```

两处与 glibc/musl 的刻意差异：`RTLD_LAZY` 被接受但绑定总是立即完成；`RTLD_NEXT` 被 `dlsym()` 拒绝（`RTLD_DEFAULT` 可用）。`dlerror()` 是每进程而非每线程的。

`bin/dltest` 应用是启动期自测试，覆盖整个栈 —— 宿主 ABI、绝对路径/soname/`DT_NEEDED` 加载、跨对象重定位、构造/析构顺序、引用计数、`dladdr`、错误路径、八个并发对象的 slot 释放/复用，以及一个 `wxfault` 模式，可证明地向插件只读 text 写入会触发 data abort。在 `porting.qemu` 上报告 **94 项检查，0 失败**。

完整机制见 wiki 章节 [25 运行时动态加载（dlopen）](docs/wiki/25-dlopen.zh.md)。

## 主机环境要求

至少需要：

- `make`
- 与目标架构匹配的交叉工具链
- 模拟器目标需要 QEMU
- ext2/ext3 镜像创建需要 `e2tools` 和 `mke2fs` 或 `e2fsprogs`

### 典型 Linux 软件包

```bash
sudo apt-get install make qemu-system-arm qemu-system-aarch64 qemu-system-misc e2tools e2fsprogs
```

在 macOS 上，用 Homebrew 或其他包管理器安装同类工具，外加目标架构所需的交叉编译器。

## 使用 porting.qemu 快速上手

`porting.qemu/` 是最容易的起点，因为它完全跑在 QEMU 里，开箱即用的开发流程最完整。

### 1. 构建根文件系统

```bash
cd porting.qemu/system
make x
make sd
```

这会把根文件系统暂存到 `system/build_aarch64/virt/rootfs/`，并在 `porting.qemu/system/` 下生成 `root_aarch64.img`。镜像默认 ext3；给 `make sd` 传 `FS=ext2` 或 `FS=ext4` 可生成 ext2/ext4 镜像。

### 2. 构建内核

```bash
cd porting.qemu/kernel
make
```

`porting.qemu` 的默认配置是：

- `ARCH=aarch64`
- `SMP=yes`
- `PAGE_SIZE=16k`

近期内核工作还为面向 AArch64 的移植增加了 `64k` 页支持。

### 3. 在 QEMU 中运行

```bash
cd porting.qemu/kernel
make run
```

当前 QEMU 配方包括：

- RAM framebuffer 输出
- VirtIO 块存储
- VirtIO 网络
- VirtIO tablet 和键盘设备
- VirtIO 声音
- 挂载为 `hostshare` 的 9P 宿主共享
- 通过 `QEMU_HOSTFWD` 或 `QEMU_NETDEV` 的可选宿主端口转发

### 4. 登录

来自 `system/basic/etc/passwd` 的默认用户：

| 用户 | 密码 |
|------|----------|
| `root` | `root` |
| `misa` | `misa` |
| `guest` | 空 |

## 常用构建目标

### `porting.qemu/system`

```bash
make basic    # 仅基础用户空间
make network  # 基础用户空间 + 网络
make gui      # framebuffer GUI 栈
make x        # 完整桌面栈
make projs    # 构建 projects/ 应用（在系统构建之后）
make projs vulkan opengl  # 只构建指定项目
make dev      # 构建 devtools/ 原生工具链（在系统构建之后）
make sd       # 生成 ext3 rootfs 镜像（支持 FS=ext2 / FS=ext4）
make clean
make clean projs          # 只清理 projects/，保留系统构建
make clean projs vulkan   # 只清理指定项目
make clean dev            # 只清理 devtools/，保留系统构建
```

### `porting.qemu/kernel`

```bash
make          # 构建内核镜像
make asm      # 生成内核汇编 listing
make run      # 带 GUI 启动 QEMU
make run-headless
make run-gui  # 同 make run（显式 GUI 形式）
make run-gui-hvf  # 用 QEMU HVF（宿主 CPU）加速的 GUI 运行
make runasm   # 带指令 trace 启动
make debug    # QEMU 暂停，GDB server 在 :26000
make debugasm
make gdb
```

### 常见变体

```bash
# 构建 32 位 ARM virt rootfs 和内核
cd porting.qemu/system && make ARCH=arm x && make ARCH=arm sd
cd ../kernel && make ARCH=arm && make ARCH=arm run

# 强制指定 QEMU 显示后端
QEMU_DISPLAY_OPTS=cocoa make run

# 自定义宿主端口转发
QEMU_HOSTFWD='hostfwd=tcp:127.0.0.1:2022-:22' make run
```

## 使用其他目标

大多数机器移植遵循同一模式：

1. 在 `hardwares/<target>/system` 构建目标根文件系统
2. 生成 ext2/ext3 镜像或板卡特定的存储镜像
3. 在 `hardwares/<target>/kernel` 构建内核
4. 在 QEMU 中运行，或按情况部署到 SD 卡、eMMC 或板卡存储

面向 SD 卡的流程见 `hardwares/README.md` 和 `hardwares/*/system` 下的按目标配方。

## 源码阅读指南

想快速理解代码库，从这里开始：

1. `kernel/kernel/src/`：调度器、进程状态、IPC、信号和 VM
2. `kernel/platform/`：按架构区分的启动、中断和 MMU 差异
3. `system/basic/sys/`：`init`、`core` 和 `vfsd`
4. `system/gui/` 和 `system/xwin/`：图形、桌面和 X 客户端 API
5. `system/network/`：守护进程、工具和协议支持
6. `porting.qemu/`：最简单的完整启动路径
7. `hardwares/raspix/` 和 `hardwares/raspi5/`：最活跃的硬件 bring-up 工作

## 文档

- wiki 章节 [29 KUDA 上的 PyTorch](docs/wiki/29-pytorch.zh.md) —— KUDA 计算层上的 PyTorch 兼容推理子集重大节点
- wiki 章节 [30 KUDA 上的 vLLM](docs/wiki/30-vllm.zh.md) —— vLLM 兼容推理服务子集重大节点：微内核上的 continuous batching、paged KV cache 与 OpenAI 兼容 HTTP 服务器
- wiki 章节 [31 kudacc：全自研的跨平台 CUDA 编译器](docs/wiki/31-kudacc.zh.md) —— 一份 CUDA 源码到 sm_87 + Adreno 690 + V3D 7.1 + RV64+RVV/IME2 + AMD gfx1151 + Apple9 `ops.m4` 二进制，无需 NVIDIA 工具链；GA10B 板级验证的算子逐位对拍，raspi5 板级验证的 `ops.v3d`（selftest 0 FAIL / 504 PASS，q6k pad 重排 decode +38%），RV 路径经 QEMU 与 K3 板级验证，Apple M4 板级验证解码（split-K/拆归约战役后 204–206 tok/s）
- wiki 章节 [32 KUDA Graph：CUDA 兼容的发射编排](docs/wiki/32-kuda-graph.zh.md) —— KUDA 上的 CUDA graph 面：显式建图与流捕获、实例化预构建 GA10B QMD 模板实现一次门铃的批次回放、Adreno 690 / SpacemiT K3 / A210 TORQ / raspi5 V3D 经各自发射分发的有序回放，核心对无 graph 路径后端诚实返回 `NOT_SUPPORTED`；宿主 + sanitizer 验证，raspi5 graph 回放已板级验证
- [A210 CPU RVV 与 TORQ-Tile](docs/a210/README.md) 介绍构建、RAM 启动和模型验证。
- `docs/benchmark/` 下的板卡跑分手把手指南 —— 构建 → 制作 SD 卡 → 上板启动 → 跑端侧 LLM 基准 → 对照预期结果，踩坑与诊断集中在独立章节：
  - [Q8B（高通 8gen3，Adreno 690）KUDA 跑分](docs/benchmark/q8b-kuda-step-by-step.zh.md)
  - [Orin Nano（GA10B）LLM 跑分](docs/benchmark/orin-nano-step-by-step.zh.md)
  - [raspi5（VideoCore VII，V3D 7.1）KUDA 跑分](docs/benchmark/raspi5-kuda-step-by-step.zh.md)
  - [Strix Halo（Radeon 8060S，gfx1151）LLM 跑分](docs/benchmark/amd-strix-halo-step-by-step.zh.md)
  - [Apple M4（AGX G16G，Apple9）KUDA 跑分](docs/benchmark/apple-m4-kuda-step-by-step.zh.md)
- `porting.qemu/` 和 `hardwares/*/`：目标特定构建文件
- `kernel/platform/` 和 `system/platform/`：架构和构建规则
- `hardwares/README.md` 和按目标的 `docs/` 树：板卡笔记和截图

## 关于子模块

本仓库可能依赖子模块，取决于 checkout 状态。当前 `.gitmodules` 引用了如下树：

- `hardwares`
- `projects`

如果文档中提到的目录在本地缺失，请先初始化子模块再构建或探索完整软件集。

## 贡献

欢迎贡献。Bug 报告、平台笔记、板卡 bring-up 发现、文档改进和 pull request 都很有价值。

## 许可证

本项目按 `LICENSE` 中的条款授权。
