# 27 主流平台的 GPU 支持

> 语言: [English](27-gpu.md) | **中文**
>
> 目标：看清同一套 EwokOS 图形栈如何驱动**六个真实 GPU 家族**——
> Broadcom VideoCore IV/VI（树莓派 1..4）、VideoCore VII（树莓派 5）、
> Qualcomm Adreno 690（SC8280XP / 8gen3）、NVIDIA GA10B（Jetson Orin Nano）、
> AMD Radeon 8060S（Strix Halo，gfx1151）与 Apple AGX（M4，Apple9）——
> 靠的是共享的守护进程/IPC 形态、每机器各自的着色器编译器，以及"CPU 优先"的
> 回退契约；并了解每块板子今天已经验证到什么程度。
>
> 本章建立在 [13 图形系统与窗口系统](13-graphics.zh.md)、
> [09 IPC](09-ipc.zh.md) 与 [23 缓存维护](23-cache.zh.md) 之上。
> CUDA 兼容的计算层有独立一章：[28 KUDA](28-kuda.zh.md)。
> 术语汇总见[术语表](99-glossary.zh.md)。

EwokOS 没有宿主式 GPU 驱动栈（没有 DRM/KMS（Direct Rendering Manager /
Kernel Mode Setting，直接渲染管理器/内核模式设置），没有 mesa gallium 驱动，
没有厂商内核模块）。每块 GPU 都**直接在用户态编程**：机器 BSP（Board Support
Package，板级支持包）库把芯片点亮，共享守护进程（`g2dd`）统一负责提交，
`projects/` 下的 API 栈（GLES2/EGL、Vulkan、OpenCL、KUDA）在设备上编译着色器、
通过 IPC（Inter-Process Communication，进程间通信）派发任务。处处成立的不变量：
**CPU 路径是参照实现；GPU 只能加速，绝不能改变结果。**

下面每条代码引用都指向真实文件：

| 层次 | 文件 |
|---|---|
| GLES2/EGL 前端 + 引擎适配器 | [`projects/opengl/libs/gles/`](../../projects/opengl/libs/gles/) |
| 共享 mesa GLSL→NIR 编译器前端 | [`projects/opengl/libs/gles/pglcompiler/`](../../projects/opengl/libs/gles/pglcompiler/) |
| Vulkan 运行时（CPU + GPU 设备） | [`projects/vulkan/libs/vulkan/src/`](../../projects/vulkan/libs/vulkan/src/) |
| OpenCL 运行时（CPU + GPU 设备） | [`projects/opencl/libs/opencl/src/`](../../projects/opencl/libs/opencl/src/) |
| 2D/3D/CL 客户端库（IPC 动词） | [`system/gui/libs/g2dclient/`](../../system/gui/libs/g2dclient/) |
| 共享 GPU 守护进程 | [`system/gui/drivers/g2dd/g2dd.c`](../../system/gui/drivers/g2dd/g2dd.c) |
| 树莓派 GPU 库（V3D 2.1/4.2/7.1） | [`hardwares/raspi5/system/libs/videocore/`](../../hardwares/raspi5/system/libs/videocore/)、`hardwares/raspix/system/libs/videocore/` |
| Pi 5 着色器编译器（V3D 7.1 QPU） | [`hardwares/raspi5/system/libs/v3dcompiler/`](../../hardwares/raspi5/system/libs/v3dcompiler/) |
| Pi 4/CM4 着色器编译器（V3D 4.2 QPU） | [`hardwares/raspix/system/libs/v3dcompiler/`](../../hardwares/raspix/system/libs/v3dcompiler/) |
| Adreno 驱动库 | [`hardwares/qcom/8gen3/system/libs/adreno/`](../../hardwares/qcom/8gen3/system/libs/adreno/) |
| Adreno 着色器编译器（ir3） | [`hardwares/qcom/8gen3/system/libs/adrenocompiler/`](../../hardwares/qcom/8gen3/system/libs/adrenocompiler/) |
| GA10B 驱动库 | [`hardwares/nvidia/orin.nano/system/libs/ga10b/`](../../hardwares/nvidia/orin.nano/system/libs/ga10b/) |
| GA10B 着色器编译器（sm_87 SASS） | [`hardwares/nvidia/orin.nano/system/libs/nvcompiler/`](../../hardwares/nvidia/orin.nano/system/libs/nvcompiler/) |
| AGX 驱动库（Apple9） | [`hardwares/apple/m4/system/libs/agx/`](../../hardwares/apple/m4/system/libs/agx/) |
| AGX 着色器编译器（Apple9） | [`hardwares/apple/m4/system/libs/agxcompiler/`](../../hardwares/apple/m4/system/libs/agxcompiler/)（vendored asahi 引擎，见 `VENDORED.txt`） |
| AGX KUDA BSP | [`hardwares/apple/m4/system/libs/kuda/`](../../hardwares/apple/m4/system/libs/kuda/)（`backend.c`、`image.c`） |

---

## 27.1 一套栈，多块 GPU

```
 应用: GLES2/EGL · Vulkan · OpenCL · KUDA          (projects/*)
        │  CPU 后端永远在场；GPU 后端按机器提供
        │  设备上编译着色器（pglcompiler 前端 + 机器后端）
        ▼
 g2dclient  ── IPC (/dev/g2d) ──►  g2dd 守护进程    (system/gui)
        │  bsp_g2d_* (2D)   bsp_g3d_* (3D)   bsp_cl_* (compute)
        ▼
 机器 BSP 库                                       (hardwares/<vendor>/<hw>)
   libvideocore (Pi)   libadreno (8gen3)   libga10b + VIC (Orin Nano)
        ▼
 GPU 本体: QPU 阵列 / a6xx CP+SP / GA10B GR+CE
```

所有移植共享三条性质：

1. **零拷贝。** GPU 任务直接跑在调用者的缓冲区上，用的是它们的*物理*地址
   （连续的 `sys_dma` / `shm_contig` 内存，见
   [05 内存管理与 MMU](05-mmu.zh.md)）。VideoCore 路径完全没有 GPU MMU
   （Memory Management Unit，内存管理单元）翻译；Adreno 的 CB0（Constant
   Bank 0，常量 bank 0）是恒等映射（`pa == iova`）；GA10B 有真正的 GMMU
   （Graphics MMU，图形内存管理单元），但驱动喂给它的仍是 DMA（Direct
   Memory Access，直接内存访问）池。碎片化导致凑不出连续段时，内核可以
   搬移可移动页腾出一段——SMP 上也可以，靠 RCU 加速会合
   （[第 33 章](33-rcu.zh.md)）。
2. **粘性、诚实的回退。** GPU 路径一旦拒绝（不支持的着色器形态、点亮失败、
   不合格的缓冲区）就上报失败；API 层 latch（锁存）到 CPU 后端。已经*提交*
   的派发绝不重放——它可能已经写过目标缓冲。
3. **缓存纪律。** 每次派发都按自家芯片的要求包上正确的 clean/invalidate
   序列（V3D L2 + TMU 写合并、Adreno UCHE、GA10B FB）；`NOCACHE` 画布跳过
   这一步。见 [23 缓存维护](23-cache.zh.md)。

## 27.2 平台矩阵

| 机器 | GPU | 2D | 3D（GLES offload） | 计算（CL / Vulkan / KUDA） | 着色器编译器 |
|---|---|---|---|---|---|
| `hardwares/raspix/`（Pi 3） | VideoCore IV，V3D 2.1 | QPU kernel 走 **SRQ** 启动器 | —（V3D 2.1 无 CSD，回退 CPU） | — | 手写 QPU 汇编（`qpuasm.py`） |
| `hardwares/raspix/`（Pi 4/CM4） | VideoCore VI，V3D 4.2 | QPU kernel 走 **CSD** | 两遍 compute 光栅化器 | Vulkan GPU 设备走 CSD；无 CL/KUDA | `v3dcompiler`（mesa V3D 4.2：NIR→VIR→QPU） |
| `hardwares/raspi5/` | VideoCore VII，V3D 7.1（12 个 QPU） | CSD，8 个 kernel，banding/tiling | 两遍 compute 光栅化器 | `bsp_cl` → V3D CSD | `v3dcompiler`（mesa V3D：NIR→VIR→QPU） |
| `hardwares/qcom/8gen3/` | Adreno 690（a6xx） | `adreno_2d` | 两遍 compute 光栅化器 | `bsp_cl` → CP ring 上的 `CP_EXEC_CS`；KUDA BSP | `adrenocompiler`（mesa freedreno/ir3） |
| `hardwares/nvidia/orin.nano/` | GA10B（Ampere，1 GPC / 4 TPC / 8 SM，sm_87） | CE blit + **VIC** 2D 引擎 | 两遍 compute 光栅化器 | nvcc cubin → GR compute 通道上的 QMD 发射 | `nvcompiler`（手写 NIR→SASS→cubin） |
| `hardwares/amd/strix.halo/` | Radeon 8060S（RDNA 3.5，gfx1151，40 CU） | MES + CP ring compute kernel | portablegl offload（两遍几何 + 逐像素 compute） | `bsp_cl` → CP ring 派发；KUDA BSP 走 g2dd CL 通道，计算与 GUI 共存 | `kudacc`（AMDGPU gfx1151 目标）；portablegl 用 `gfx1151compiler` |
| `hardwares/apple/m4/` | Apple AGX（Apple9，10 核基础版 M4） | 经 `agx` 的 AGX 2D/3D | AGX 3D 桌面路径 | KUDA BSP → AGX 动态着色器注册 + g2dd 通道上的 `KLLM_REGISTER` 动词 | `kudacc`（apple.m4 目标）→ `agxcompiler`（vendored asahi Apple9 引擎） |

表中的缩写：QPU（V3D 的 SIMD 向量处理单元）、SRQ（V3D 2.1 时代的 QPU
启动器）、CSD（Compute Shader Dispatch，计算着色器派发）、CP（Command
Processor，命令处理器）、CE（Copy Engine，拷贝引擎）、VIC（Video Image
Compositor，视频图像合成器）、GPC/TPC/SM（Graphics/Texture Processing
Cluster、Streaming Multiprocessor，图形/纹理处理簇、流式多处理器）、
SASS（NVIDIA 原生机器指令集）、cubin（CUDA binary，CUDA 二进制模块）、
QMD（Queue Meta Data，队列元数据）。

树莓派家族还带着最深的 **2D** 加速（填充、blit、alpha 混合、旋转、缩放、
ARGB8888 原位拷贝）；三代 VideoCore 的完整故事——mailbox 固件接口、SRQ 与
CSD 启动之别、资格门控、banding/tile 策略、vec4 快路径——记录在
[`hardwares/README.md`](../../hardwares/README.md)，此处不再重复。

共享的 `raspix` 镜像（Pi 3/4/5 同一个二进制）也启用了 GLES offload：
它的 `v3dcompiler` 是同一套 mesa Broadcom 后端，按 **V3D 4.2**（Pi 4/CM4）
构建。客户端在初始化时通过 g2d dev-cntl 通道查询实机 V3D 版本，遇到
不支持的芯片就回退到 CPU/NEON 光栅化器——Pi 3 的 V3D 2.1 没有 CSD
计算，Pi 5 板子则由专门的 `raspi5` 镜像（V3D 7.1）服务，所以在共享
二进制上启用 GPU 路径对每块 `raspix` 板子都是安全的。

## 27.3 树莓派 5：VideoCore VII（V3D 7.1）

Pi 5 移植把 V3D 7.1 的 QPU 阵列当作**纯计算设备**编程：BCM2712 的 binner
无法光栅化真正的图元，所以连 3D 几何也由 CSD 计算着色器完成变换、光照与
光栅化。

- **点亮**：SMS 上电 + hub AXI 踢一脚；寄存器通过 `SYS_MEM_MAP_NOCACHE`
  窗口访问（V3D 位于主 MMIO（Memory-Mapped I/O，内存映射 I/O）窗口之外）；
  V3D 时钟经固件 mailbox 钉在最高档。
- **编译器**：`hardwares/raspi5/system/libs/v3dcompiler` 在**设备上**跑
  mesa 的 `GLSL ES 3.10 → NIR → VIR → QPU` 流水线（NIR 是 mesa 的中间表示）。
- **3D 形态**：一遍逐顶点变换 + 一遍"每三角形一条 lane"的光栅化，与 CPU
  光栅化器像素级一致；全屏覆盖被细分成网格 mesh（曾经"每个带纹理三角形一个
  workgroup"的画法把 GPU 卡死——见顶层 README 里的 `vkolddisp` 修复）。
- **计算**：`bsp_cl.c` 委托 `libvideocore` 的 `vc_cl`，在 shm/dma 缓冲上
  零拷贝；点亮是惰性、幂等、latch 的。
- **内存余量**：offload framebuffer 按几何级数增长，于是拖拽改窗口大小只会
  触发少数几次真实重分配，而不会耗尽连续内存池（那会让应用悄悄 latch 到
  CPU）。

`opengl` 应用（`teapot`、`gears`、`3ddemo`、`matrix`、`Fireworks`、
`imgui_demo`、`ocean`……）与 Vulkan/OpenCL 演示都通过同一套前端走这条路径。

## 27.4 Qualcomm 8gen3：Adreno 690（a6xx）

SC8280XP 移植驱动 Adreno 690 的方式与 freedreno/turnip 驱动一致，但完全在
用户态完成：

- **固件与点亮**（`libadreno`：`adreno_fw.c`、`adreno_gmu.c`、
  `adreno_gpucc.c`、`adreno_rpmh.c`）：Qualcomm 签名的 zap shader、GMU 与
  SQE 固件从 `/firmware` 加载（从板子的固件分区打包而来，从不提交进 git）；
  GMU（Graphics Management Unit，图形管理单元）经 RPMh（Resource Power
  Manager hardened，资源电源管理器）电源域启动，随后 CP ring 归驱动所有
  （`adreno_ring.c`）。
- **编译器**：`adrenocompiler` 把共享 mesa GLSL→NIR 前端与 mesa 的
  **freedreno/ir3** 后端（`adreno_backend.c`）配对，补上 gallium 通常做的
  compute NIR lowering（系统值、共享内存偏移、uniform→UBO 0 带字节偏移）。
  目标固定：`fd_dev_id {690, 0x060900ff}`。
- **计算派发**：`bsp_cl.c` 通过 `adreno_3d_program_load` 加载序列化的
  `adreno_prog_blob_t`（与 GLES 路径同一张表），每个 NDRange 提交一条
  `CP_EXEC_CS`；`__global` 参数按解析出的物理基址绑定为 UAV（Unordered
  Access View，无序访问视图）描述符——CB0 恒等映射，所以这是零拷贝。
- **纹理**：compute 采样走 a6xx 的 **bindful** 模型——纹理与采样器描述符
  放在独立的 BO 区域，由 `SP_CS_TEXMEMOBJ_BASE` / `SP_CS_SAMPLER_BASE`
  指向，用 `CP_LOAD_STATE6_FRAG` 预载；未绑定的采样槽位会*拒绝*回 CPU，
  绝不悄悄按零采样。
- **门控**：整条路径靠 `ADRENO_ENABLE=1` 加一次成功的 `adreno_3d_init`
  选入；探测结果是粘性的。有一条值得记住的硬件契约：全屏 compute 输出
  framebuffer 的行距必须 **64 字节对齐**——否则 a6xx 的行寻址会卡死
  （已在守护进程/客户端契约中修复）。
- **NPU**：Hexagon HTP 是独立加速器（`libadrenonpu`、`apps/nputest`），
  不属于 Adreno 图形路径。

板级已验证：GLES 应用、Vulkan 应用（`vkteapot`、`vkmatrix`、`vkfonts`、
`vkolddisp`）、OpenCL 演示，以及 KUDA 驱动的 LLM（Large Language Model，
大语言模型）推理（[28 KUDA](28-kuda.zh.md)）。

## 27.5 NVIDIA Jetson Orin Nano：GA10B（Ampere，sm_87）

零售版 Tegra234 烧了 `priv_sec_en` 熔丝，不走完 NVIDIA 完整的**安全启动链**
就无法使用 GPU。`libga10b` 驱动恰恰在用户态把这条链走完了（细节与寄存器证据
见 [`ga10b-3d-handover.md`](../../hardwares/nvidia/orin.nano/docs/ga10b-3d-handover.md)）：

```
BPMP 电源/时钟/复位 → 芯片识别 (0x17b) → 熔丝拓扑 (1 GPC/4 TPC/8 SM)
 → ACR-GSP HS 启动 (WPR1 carve-out) → PMU RTOS 启动 (+ FBQ RPC: INIT_WPR_REGION,
   BOOTSTRAP_GR_FALCONS) → FECS/GPCCS HS 签名 → FECS ctxsw INIT_DONE
 → golden context 保存 → 每通道 compute/graphics 通道
```

缩写：BPMP（Boot and Power Management Processor，启动与电源管理处理器）、
ACR-GSP（Access Control Region – GPU System Processor，访问控制区–GPU 系统
处理器）、WPR（Write Protected Region，写保护区）、PMU（Power Management
Unit，电源管理单元）、RTOS（Real-Time Operating System，实时操作系统）、
FECS/GPCCS（前端/GPC 上下文切换 falcon 微控制器）、HS（High Security，高安全
签名级）。

两条根因级点亮教训值得记住：PMU RTOS 会阻塞在自己的调试日志环上，直到主机
ack 读偏移（纯轮询驱动必须把它排空）；非 MIG 的 golden context 需要先把全局
ctx 缓冲（pagepool / bundle cb / attrib cb）提交上去，再提交 sw bundle，
每通道地址通过 patch buffer 修正。

在这个地基之上：

- **CE（Copy Engine）** blit 不需要任何 GR falcon 就能通过——M0  sanity
  检查（`ga --hw ce`）。
- **计算（M1）**：真实 `nvcc` 产出的 **sm_87 cubin** 被解析、上传进 GMMU v2
  虚拟机，并经 GR compute 通道上的 **QMD v3.0** 发射（`ga10b_compute.c`）；
  `vectorAdd`（1024 元素，4 block × 256 线程）已板级验证。cubin 解析器与
  QMD 构建器与 `projects/kuda` 共用（[28 KUDA](28-kuda.zh.md)）。自研的
  nvcc 替代编译器 kudacc 的 GA10B、raspi5 与 Adreno 690 目标均已板级验证
  （GA10B 对照 nvcc 参考档逐位一致并驱动连贯 LLM 解码；Adreno 690 于
  2026-12-17 签核 68 核 q8b 镜像的数值等价，pp/tg 追平并反超手写基线，
  见 [31 kudacc](31-kudacc.zh.md)）；当前计算路径仍消费
  nvcc 产出的 cubin。
- **3D**：`nvcompiler` 是手写的纯 C **NIR → sm_87 SASS** 后端（编码器 +
  活跃性分析/线性扫描寄存器分配 + 结构化控制流），合成的 cubin 走同一条
  QMD 路径。它与 nvcc 13.5 的输出逐位对齐验证，并在宿主上用差分 warp 模拟器
  oracle 校验。真实 `ocean` 着色器板上编译约 0.1 s，3840×2160 渲染
  18–23 fps；`cube`/`teapot`/`3ddemo`/`matrix` 通过 GA10B 在 X 桌面上并发
  运行，`g3dtest` 套件把 7 个场景与 CPU 参照做像素级比对。
- **VIC**：独立的 Video Image Compositor 引擎负责 2D（填充/blit/缩放/旋转），
  已集成进 xwin 桌面
  （[`vic-2d-handover.md`](../../hardwares/nvidia/orin.nano/docs/vic-2d-handover.md)）。

Orin 基础移植（UEFI（Unified Extensible Firmware Interface，统一可扩展固件
接口）加载器、ramfs 救援 shell、以太网）见
[`hardwares/nvidia/orin.nano/README.md`](../../hardwares/nvidia/orin.nano/README.md)。

## 27.5a Apple M4：AGX（Apple9）

M4 移植是第六个 GPU 家族，也是第二个计算路径**不独占 GPU** 的家族：板子带 GUI
启动，`g2dd` 已经持有 AGX 提交队列，所以 KUDA BSP
（[`backend.c`](../../hardwares/apple/m4/system/libs/kuda/src/backend.c)）
走守护进程已有的通道，而不是重新初始化芯片。

- **AGX 驱动库。** [`hardwares/apple/m4/system/libs/agx/`](../../hardwares/apple/m4/system/libs/agx/)
  点亮 GPU（`agx_boot.c`），持有 UAT 页表与动态着色器表，并暴露桌面使用的
  2D/3D 路径。
- **着色器编译器。** [`agxcompiler`](../../hardwares/apple/m4/system/libs/agxcompiler/)
  是 vendored 的 GravityLinux Apple9 计算引擎（上游分支与 commit 记录在
  `VENDORED.txt`），由 `m4_pglc.c` / `m4_blob.c` 包装，把 kudacc 生成的 GLSL
  编译成 Apple9 机器码。桌面 3D 路径**不用**它：`PGL_G3D_COMPILER_DIR` 指向
  [`libs/m4pglc/`](../../hardwares/apple/m4/system/libs/m4pglc/)，那是一个
  预编译核后端，按源码精确匹配把 portablegl 固定的几何 GLSL 映射到内嵌的
  Apple9 kernel id，其余一律拒绝——这正是该机器导出 `PGL_G3D_FRONTEND=no`
  的原因。
- **动态着色器注册。** AGX 驱动确实带一套固定的预注册 kllm compute 基线着色器
  （[`shaders/*.comp`](../../hardwares/apple/m4/system/libs/agx/shaders/)，以
  `agx_kllm_shaders_gen.h` 内嵌并按 id 查表），但 KUDA BSP 不用它们：
  `m4_shader_register` 通过 g2dd 通道上的 `KLLM_REGISTER` 动词按需懒注册
  kudacc 镜像里的每个 kernel，而 `g2dd_handle_kllm_register` 会先重新校验这份
  不可信的客户端 blob（magic、`cmd_bytes` ≤ 1 MB、DMA 窗口边界、偏移/尺寸/对齐、
  `code_entry`、local size ≤ 1024、NUL 结尾的名字），再交给
  `agx_shader_register`。该表只有 **64** 个动态槽位（`AGX_DYN_SHADER_MAX`），
  注册按内容哈希去重（FNV-1a 覆盖名字 + main + launch + ABI 字段，与 BSP
  bench 缓存同一套做法），重复的客户端进程复用槽位而不再泄漏。仍没有注销
  动词：一次 `g2dd` 生命周期内 **64 个不同 kernel** 仍是硬上限，超出会返回
  `LAUNCH_OUT_OF_RESOURCES`。
- **计算子集。** Apple9 计算子集拒绝 `__shared__` 与 warp shuffle，并把动态
  launch 槽限制在 256 字节（`82 + 24 × resources`，即最多 7 个 package
  resource）。子集之外的 kernel 会**带明确原因被省略**——绝不静默错编。

**验证状态。** 板级移植本身已验证（UEFI 加载器 → ANS2 NVMe ext3 rootfs、
10 核 SMP、HDMI 与 Type-C DP 5120×2160@60 HiDPI 桌面、AGX 2D/3D、BCM4388
Wi-Fi/BT、DWC3 USB host、音频、H.264/HEVC/VP9 解码）。其上的 KUDA/kudacc
计算栈现已**上板验证**：70 核 `ops.m4` 镜像通过板上 `kuda_vec_add` CPU 孪生
套件，`llm` 解码路径在 AGX 上以逐位一致的 token id 运行，合成解码形状下
tg127 达 **204–206 tok/s**——相对 28.19 tok/s 的起点提升 7.2 倍，来自
split-K / 拆归约优化战役，全程记录见
[M4 benchmark 指南](../benchmark/apple-m4-kuda-step-by-step.zh.md)。后端见
[28 KUDA](28-kuda.zh.md)，目标、被省略 kernel 清单以及与 Strix Halo 的效率
对比见 [31 kudacc](31-kudacc.zh.md)。

## 27.6 共享编译器前端与 `PGL_G3D`

四台具备 3D 能力的机器共享同一个 vendored mesa **GLSL→NIR 前端**
（`projects/opengl/libs/gles/pglcompiler`，上游版本钉在 `VENDORED.txt`）。
每台机器通过自己 `system/make.inc` 里的两个变量选择后端：

```make
export PGL_G3D=yes                     # 是否构建 GPU offload 路径
PGL_G3D_COMPILER_DIR := .../libs/v3dcompiler      # raspi5（V3D 7.1）/ raspix（V3D 4.2）
#                       .../libs/adrenocompiler   # qcom/8gen3
#                       .../libs/nvcompiler       # nvidia/orin.nano
```

后端自身不带编译器的机器（只有预编译 kernel）会导出 `PGL_G3D_FRONTEND=no`，
此时共享前端既不构建也不合并——M4 正是这样，而 kudacc 宿主侧的 `kudacc-m4`
仍然链接共享前端加 vendored 的 Apple9 引擎（[31](31-kudacc.zh.md)）。

引擎适配器（`gles/src/engine/pgl_engine.c`）逐 draw 决定 CPU 还是 GPU；
Vulkan 与 OpenCL 运行时复用同一份编译器契约（`pglcompiler.h`）服务各自的
GPU 设备，先把 SPIR-V / OpenCL-C 转译成 GLSL ES 3.10 compute。凡超出 GPU
子集的一律**拒绝，绝不误编译**，改由 CPU 后端执行，结果完全一致。

## 27.7 动手试试

| 平台 | 构建门控 | 跑什么 |
|---|---|---|
| raspi5 | `hardwares/raspi5/system/make.inc` 里 `PGL_G3D=yes`（默认） | `teapot`、`ocean`、`vkteapot`、`cltest`、`vktest` |
| raspix（Pi 4/CM4） | `hardwares/raspix/system/make.inc` 里 `PGL_G3D=yes`（默认；运行时 V3D 版本门控选中 Pi 4） | 同一批 GLES 演示；Vulkan 应用 |
| qcom/8gen3 | `PGL_G3D=yes` + 运行时 `ADRENO_ENABLE=1` | 同一批 GLES/Vulkan/CL 应用；`kuda_vec_add /lib/kuda/ops.q8b` |
| nvidia/orin.nano | `PGL_G3D=yes`（默认） | `ga --hw ce/pmu/compute`、`g3dtest`、`ocean`、四个 GLES 演示 |

`vktest`/`cltest` 会把每个基准跑两遍（CPU 设备 vs GPU 设备）并打印加速比
表——在 Pi 5 的 V3D 路径上，compute 基准相对 CPU 解释器可达约 40–270×，
这也是确认 GPU 路径真的 engaged 的最快办法（悄悄回退 CPU 时只会显示约 1.0×）。

---

下一章：[28 KUDA：CUDA 兼容的计算层](28-kuda.zh.md)——driver API 兼容层、
核心/BSP 分层，以及它如何在 Adreno 690 上驱动 LLM 推理。