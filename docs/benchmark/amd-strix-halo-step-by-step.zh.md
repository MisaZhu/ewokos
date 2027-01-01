# Strix Halo 手把手：构建、启动盘、GPU 验证与 LLM 跑分

板：AMD Ryzen AI Max+ 395 / Radeon 8060S（gfx1151），EwokOS x86-64。
流程：**构建 → 制作启动盘 → 启动测试 → GPU 算子校验 → 跑 LLM → 对照预期结果**。
问题排查集中在第 8 章。

机器目录：`hardwares/amd/strix.halo`。

## 1. 前置条件

- x86-64 Linux 构建主机，具备 `gcc`、`binutils`、`make`、`python3` 与
  `sha256sum`。板级构建为原生构建，不使用交叉前缀。
- 目标板具备 UEFI 固件（Legacy BIOS 仅用于 QEMU 回归）。
  本文的 1B 模型在 16 GB 内存机器上即可运行。
- 可选：带 OVMF 的 QEMU，用于 `kernel` 下的运行目标。
- 模型：`Llama-3.2-1B-Instruct` GGUF Q4_K_M，板端约占 0.74 GiB。
- 显示或串口控制台。无串口的机器用 GOP/VGA 控制台查看早期日志。

以下命令均在机器目录内执行，另有说明除外。

## 2. 构建

### 2.1 内核与用户态

```bash
cd hardwares/amd/strix.halo

./build.sh kernel            # kernel/kernel.elf, kernel/kernel.img
./build.sh system            # 完整 rootfs 暂存到 system/build_x86/
```

`build.sh` 会 undefine 构建主机的 `__linux__` 系列宏，使共享代码走
EwokOS 分支。`basic` 为纯控制台 profile，默认 `xwin` 为完整系统。

### 2.2 GPU 算子镜像

KUDA 镜像由共享源码树生成：

```text
projects/kuda/scripts/ops_all.cu
```

板级规则先暂存为：

```text
system/build_x86/strix.halo/rootfs/lib/kuda/ops.gfx1151
```

`./build.sh system` 末尾会执行 `final`，把暂存 rootfs 复制到
`system/build_x86/`；下文检查均以该最终目录为准。

默认行为：

- `projects/kudacc/bin/kudacc` 存在时，从 `ops_all.cu` 重新生成；
- 否则安装仓库内的 `projects/kuda/cubin/ops.gfx1151`，并在构建输出中
  标明使用的是预编译镜像。

显式重新生成：

```bash
make -C projects/kudacc
make -C hardwares/amd/strix.halo/system/libs/kuda image \
     KUDACC="$PWD/projects/kudacc/bin/kudacc"
```

校验与仓库镜像逐字节一致：

```bash
sha256sum projects/kuda/cubin/ops.gfx1151 \
          system/build_x86/lib/kuda/ops.gfx1151
```

不一致说明编译器或 `KUDACC_AMDGPU` 输入集合发生变化；不要拿新镜像与
旧镜像上的性能数据混比。

### 2.3 LLM 程序

```bash
./build.sh projects
./build.sh tools             # 可选板级测试工具
./build.sh system final     # 把刷新后的暂存 rootfs 复制到 system/build_x86
make -C system initramfs     # system/initramfs.img（16 MB bootstrap）
```

该目标先构建 `projects/kuda`，再构建 `projects/llm`，产物进入同一
rootfs 暂存树；`final` 后进入可部署目录。

### 2.4 打包前四项检查

```bash
ls -l kernel/kernel.elf
ls -l system/initramfs.img
ls -l system/build_x86/bin/llm
ls -l system/build_x86/lib/kuda/ops.gfx1151
```

四项都存在后再制作启动盘。

## 3. 启动盘

参考布局为一块盘两个分区：

| 分区 | 大小 | 文件系统 | 内容 |
|---|---|---|---|
| p1 | 256 MB | FAT32 | `EFI/ewokos/BOOTX64.EFI`、`KERNEL.ELF`、`ROOTFS.IMG` |
| p2 | >= 512 MB | ext3 | 完整 rootfs |

`ROOTFS.IMG` 是 `system/initramfs.img`（16 MB bootstrap）。持久根来自
p2，由 `/etc/kernel/kernel.conf` 中的 `rootfs = nvme` 选择。

需要打包镜像时：

```bash
./build.sh system sd ROOTFS_MB=256   # -> system/root_x86.img
```

复制并校验：

```bash
sha256sum kernel/kernel.elf system/initramfs.img system/root_x86.img
```

`tools/install-grub.sh` 与 `tools/install-esp.sh` 给出参考安装流程。
任何能把 `KERNEL.ELF` 与 `ROOTFS.IMG` 传给内核的引导器都等价。

## 4. 启动测试

以 UEFI 模式启动，早期输出应包含：

```text
kuda: gfx1151 probe rc=0
```

进入 shell 后执行算子校验：

```bash
/bin/kuda_op_check /lib/kuda/ops.gfx1151
```

健康板卡上每项均为 `PASS`，最后一行是：

```text
opcheck: DONE fails=0
```

末尾的 launch/带宽探针只作参考；性能判断以 LLM 和 profile 表为准。

无串口的机器通过 GOP/VGA 控制台查看同样输出，或把输出重定向到 rootfs
上的文件。

## 5. 运行 LLM

把 GGUF 文件放到 rootfs（例如 `/llama.gguf`），执行：

```bash
/bin/llm --raw /llama.gguf --prompt France --tokens 32 --ctx 128 \
         --cubin /lib/kuda/ops.gfx1151
```

profile 模式：

```bash
/bin/llm --raw /llama.gguf --prof --prompt France --tokens 32 --ctx 128 \
         --cubin /lib/kuda/ops.gfx1151
```

`--prof` 会逐 launch 同步，适合核级归因；其 decode 绝对值不能与非 prof
档直接比较。生成 token 数至少取 8，decode 读数才有意义。

常用开关：

| 变量 | 含义 |
|---|---|
| `KUDA_GEMV3=0/1` | 关闭/开启融合 Q4K 多矩阵 launch |
| `KUDA_GEMV_WARPS` | GEMV warp 上限（32..4096） |
| `KUDA_GEMV_BLOCK` | 线程块大小（64..1024，32 的倍数） |
| `LLM_PACKED_GEMV=0` | 镜像支持时关闭 Q4K/Q6K packed 布局 |

## 6. 预期结果

当前默认配置为 64 KiB GART fragment 的非 prof 运行：

| 配置 | decode |
|---|---:|
| `GART_FRAG=4`（默认） | 154 tok/s（771 ms / 120 token） |
| `GART_FRAG=0`（4 KiB） | 82 tok/s |
| `GART_FRAG=9`（2 MiB） | 140-150 tok/s |

decode 会随板卡时钟状态有几个百分点的波动，低于约 5% 的差异应视为噪声。

下面的分类表是较早的 4 KiB `--prof` 参考，用于核级归因，早于当前提交路径，
不代表当前默认吞吐。

| 类别 | 调用 | 耗时 | 单次 | 带宽 |
|---|---:|---:|---:|---:|
| rmsnorm | 1089 | 38.4 ms | 35.3 us | - |
| add/mul/silu | 528 | 19.8 ms | 37.6 us | - |
| rope | 528 | 9.6 ms | 18.2 us | - |
| attention | 528 | 10.8 ms | 20.5 us | - |
| gemv q4k（融合） | 1888 | 207.3 ms | 109.8 us | 74.4 GB/s |
| gemv q6k | 528 | 65.5 ms | 124.0 us | 59.0 GB/s |
| lm_head | 32 | 45.6 ms | 1425 us | 151.2 GB/s |
| decode | 32 tok | 381 ms | - | 81.5 tok/s |

同板纯拷贝带宽约 196.4 GB/s。q4k/q6k 与拷贝上限的差距属于核内优化空间，
不是主机或 launch 假象。

1 GiB GART 孔径让权重常驻，64 KiB fragment 让地址翻译留在 L1 TLB 内。
融合 Q4K 把 q/k/v 与 gate/up 合成一次 launch，q4k 调用数由 3168 降到
1888；旧的 512 MiB 孔径基线约 70.5 tok/s。

kernel 逐个提交，前一个 dispatch 退役后才启动下一个，但 CPU 在 GPU 执行
当前 kernel 时就已写好下一次提交：完整 CPU 往返的 launch 实测 14.1 us，
而 GPU 侧 dispatch 为 8.8 us，把这段工作重叠起来约值 25% 的 decode。

### 6.1 图形吞吐与提交链路

`g2dtest` 1920x1080 默认组的单帧耗时（同一块板、同一构建链，单位 us）：

| 操作 | 优化前 | 优化后 |
|---|---:|---:|
| `fill_rect`（不透明填充） | 52 | 42 |
| `fill_alpha`（半透明填充） | 65 | 52 |
| `blit_opaque`（1:1 拷贝） | 70 | 51 |
| `blit_alpha`（1:1 混合） | 73 | 66 |
| `rotate_180` | 72 | 52 |
| `rotate_90_pingpong` | 404 | 76 |
| `rotate_45_bbox` | 259 | 226 |
| `scale_to_1to1` | 70 | 52 |
| `gaussian_blur_r2` | 270 | 174 |
| `mixed_frame`（fill+blit+alpha） | 197 | 159 |

3840x2160 下同一路径实测：`fill_rect` 约 82 us，1:1 拷贝/旋转 180/同尺寸
缩放约 342–345 us。图形链路改动：

- 生成 gfx1151 `uint4` 向量化计算核用于不透明/半透明填充、1:1 矩形拷贝和
  180° 旋转（不满足 16 字节对齐时回退原标量核）；同尺寸 `scale_to` 走拷贝
  快路径；半透明混合本身已受三流带宽限制。
- 90° 旋转改为 16×16 LDS 分块转置（源/目的均按 `uint4` 合并访问）；任意
  角度旋转按 4 行/线程复用逆旋转坐标；高斯模糊增加 r2/r4 的 4 像素向量
  可分离核，320x200 参考测试逐位一致。
- 同步 G2D/G3D 提交去掉门铃后的 PCIe 读回，fence 等待完成后恢复 GRBM
  选择；保留每次提交前的缓存失效与提交后的写回。
- GART map/unmap 增加直接映射索引缓存，重复画布命中 O(1)，未命中回退
  线性查找。
- `gpu_submit_lock` 竞争从毫秒级 `usleep` 退避改为短自旋加 `SYS_YIELD`。

最后一项修复了多线程 present/合成并发时的串行化放大：EGL profile 中
4K 背缓冲 present 拷贝由 6.81 ms 降到 0.72 ms，4K `ocean nohud` 客户端
渲染循环约 141 FPS（`fps_async` 下可高于 60 Hz 显示节拍）。后续 staging、
光照与事件路径优化（6.2）把 4K `ocean` 提到 199-215 FPS（带全 GPU HUD
约 188 FPS）、640x480 `teapot` 提到 1678 FPS（nohud）/ 1370-1400 FPS（带 GPU
HUD）。G2D 正确性套件 69 项全部 PASS。看门狗守卫保持启用
（`aimax-guard 240 20 300`）。

### 6.2 3D 管线耗时

同板 `nohud` 最终实测（除注明外为当前 4K 桌面会话）：

| 路径 | 指标 | 优化前 | 优化后 |
|---|---|---:|---:|
| `teapot` 640x480，19200 顶点 / 6400 三角形 | FPS | 28 | 1678 nohud / 1370-1400（带 GPU HUD） |
| `teapot` CPU 顶点光照（SSE2，逐位一致） | 每帧 | 6.0 ms | 0.04 ms |
| `teapot` EGL 内部 flush | 每帧 | 28.8 ms | 0.89 ms |
| `teapot` EGL swap（墙钟） | 每帧 | 29.2 ms | 0.39 ms |
| `teapot` PGL staging + clflush | 每帧 | ~28 ms | 0.39 ms |
| `teapot` PGL IPC + fence | 每帧 | 含在上项 | 0.44 ms |
| `teapot` GPU 几何 dispatch（daemon 侧） | 每帧 | 0.58 ms | 0.58 ms |
| `teapot` x_run 事件轮询（`GET_EVT`） | 每帧 | 5.35 ms | 0.01 ms |
| `ocean` 2560x1440 全屏 compute | FPS | 205 | 205 |
| `ocean` 3840x2160 全屏 compute | FPS | 107 | 199-215 |
| `ocean` 3840x2160 GPU compute | 每帧 | 4.0 ms | 4.0 ms |

`ocean` 的 EGL fallback present blit 在 2560x1440 下为 0.29 ms，在
3840x2160 下为 0.67 ms；`teapot` 的 present blit 约 0.2 ms。显示扫描
`blit_phy` 约 60 次/秒。最终干净启动实测可连续运行 10 秒以上无 GPU 超时：
4K `ocean` 约 188 FPS，640x480 `teapot` 带 GPU HUD 1370-1400 FPS、
`nohud` 1678 FPS。

teapot 的耗时分三层压掉：

1. 客户端 staging 每帧把 19200 顶点（约 460 KiB）用逐顶点 `memcpy`
   写入 NOCACHE shm（约 28 ms），而 daemon 侧几何工作仅 0.58 ms。现在
   x86 的 GLES staging 改为 cacheable shm，并在提交 GPU 前用 `clflush`
   + `mfence` 回写本次写入范围；非 x86 保持 NOCACHE。EGL flush 由
   28.8 ms 降到 0.89 ms。
2. CPU 逐顶点 Blinn-Phong 光照原本 6.0 ms/帧；改为四顶点 SSE2 并行后
   降到 0.04 ms，19200 顶点结果与标量逐位一致（`maxdiff=0`）。
3. `x_run` 每帧调用 `X_DCNTL_GET_EVT`，受 xserverd 单线程 60 Hz 合成循环
   拖累（5.35 ms）。strix.halo 上 xserverd 开启 `multi_task=1`，并用独立的
   事件池锁在 `x_server_lock` 之外响应 `GET_EVT`，事件轮询降到 0.01 ms。
4. EGL fallback present 会把拷贝拆到 worker 线程池；在 G2D 板上每个 band
   都变成一路并发 G2D GPU blit（1250 FPS 时同时 7 路），高速下会把 GPU
   打进 fence 超时。`present_blt` 现在在 G2D 可接管两个画布时只发一次
   `graph_blt`；多线程 CPU 拷贝仅保留给非 G2D 画布。
5. ImGui HUD 原本每帧两次 GPU texcol draw，约 0.5 ms/帧（716 FPS，对照
   nohud 1250）。临时 CPU 软件光栅化方案因花屏已放弃，最终 HUD 全部留在 GPU：
   - `ImGui_ImplGLES2` 将纹理相同、裁剪框兼容的相邻命令合并为一次
     `glDrawElements`，并把 scissor 收紧到合并后顶点包围盒，teapot HUD 的
     两次 draw 合并为一次。
   - gfx1151 把每三角形一个 workgroup 的 texcol 光栅换成 32x32 像素屏幕分块
     核（8x8 线程，按三角形顺序逐像素混合、无原子操作），并通过
     `ext->dispatch_*` 只派发 scissor 覆盖的 tile；大块半透明 UI 四边形可以
     跨 tile 并行。
   - BSP 将 uniform 暂存放入 cacheable DMA 并用 `clflush`+`mfence` 回写
     （相比非缓存写每次约省 0.1 ms），保持完整 512 字节几何 karg（截断到
     144 字节会引发间歇 fence 超时），跳过冗余 GPU 颜色 clear（`pgl_Clear`
     已在 CPU 侧清共享目标，深度仍由 GPU 填充），使用 stride-6 快速解交错
     拷贝，并把深度填充、xform、raster 拆成各自等待 fence 的独立提交
     （计算队列会重叠背靠背 dispatch，读到未写完的 vout/depth）。
   - 全屏 compute 路径同样在提交前回写 cacheable uniform 暂存。

上述优化后，640x480 teapot 剩余单帧约 0.60 ms（nohud，1678 FPS）/ 约
0.72 ms（GPU HUD，1370-1400 FPS），主要受 `draw_teapot` CPU 工作（约
0.33 ms）、present swap（约 0.04 ms）和单次 GPU HUD 绘制限制；`ocean` 受
compute 限制，随像素数缩放（4K 约 4.0 ms；带 HUD 约 188 FPS）。ocean 循环
将按 tick 量化的 `usleep(1000)` 换成 `sched_yield()`，4K no-hud 由 107 提升
到 199-215 FPS。最终构建的全帧缓冲截图确认 HUD 无花屏，且全程保持
`aimax-guard 240 20 300` 看门狗武装。

### 6.3 Vulkan 接口性能

同一块板、同一构建链，`vkteapot` 与 OpenGL `teapot` 的 640x480 实测：

| 路径 | OpenGL | Vulkan |
|---|---:|---:|
| `teapot` 带 GPU HUD | 1227 FPS | 1551 FPS |
| `teapot` `nohud` | 1671 FPS | 1906 FPS |

3840x2160 `tuner` 稳态：`vktuner` 约 84-114 FPS，OpenGL `tuner`
约 88-115 FPS，处于板卡时钟状态带来的约 5% 波动范围内（Vulkan 首秒
包含冷启动/缓存阶段，初始读数偏低）。看门狗守卫保持
`aimax-guard 240 20 300` 武装。

Vulkan gfx1151 后端的图形快速路径复用 OpenGL 已编译的 tile 内核：不透明
预光照网格使用 kind1（`geom_xform_color` + `geom_raster_tile`，pos/color
双流、UBO 提供 `uMVP`），ImGui 叠加层使用 kind4
（`geom_xform_texcol` + 32x32 screen-tile texcol 光栅，stride-10 顶点、
push constant 变换、RGBA→0xAARRGGBB 纹理重排和 scissor tile 派发）。
Vulkan 生成源哈希在描述符表中映射到这些内核，缓存版本号递增使旧 blob
失效。Vulkan 首帧清除通过 `color_mask` 高位 `G2D_PGL_EXT_MASK_FILL_FB`
请求（不改变结构体 ABI），由 BSP 填充颜色/深度；ImGui Vulkan 后端合并
相邻同纹理命令并收紧 scissor，`vkteapot` CPU 光照改为 SSE2 并直接写入
映射颜色缓冲，`vktuner` 在构建覆盖网格后解除静态位置缓冲映射。快速路径
判断在管线几何准备之后进行，且仅对 BGRA 目标启用，否则回退 CPU。

### 6.4 kllm 稠密解码

`projects/kllm` 同样支持 `ARCH=x86 HW=strix.halo`，需要独占 GPU 冷初始化
（测试 init 不启动 `g2dd`），加载共享的 `/lib/kuda/ops.gfx1151` 镜像。上传
改为可缓存 GPU shm 并显式 `clflush` + `mfence`（`GFX1151_CACHEABLE=0` 可
退回 `SHM_NOCACHE`），Strix 后端在稠密解码路径默认设置 `GART_FRAG=5`
（128 KiB）。同板同模型上传由约 91 s 降到 0.43 s。解码路径默认使用 fp16
KV cache（与 vLLM 一致，`KLLM_KV_FP32` 可切回 fp32），tied Q6_K 输出头
打包为 interleaved-16 布局。融合核覆盖：寄存器 RMSNorm + Q4_K QKV + RoPE
（`q4k_qkv_norm_rope` / `q4k_qkv_q6v_norm_rope`，RoPE 查表）、
gate/up + SwiGLU + RMSNorm（`q4k_gate_silu_norm`）、残差加法 Q4_K/Q6_K
GEMV 及精确两行 warp 划分（`q4k_gemv_res` / `q6k_gemv_res_w32`）、
全 warp fp16-KV GQA（`attention_decode_gqa_h64_32`）、带最终 RMSNorm 的
打包头 GEMV（`q6k_gemv_v2_i16_w32_sx_u2_norm`），以及 greedy 解码中将
头 argmax 与下一 token embedding 合并的核（`head_argmax_next` /
`argmax_q6k_embed`），省去 128256 维 logits 往返；BSP 在相邻 dispatch
间缓存未变化的 compute-state PM4 寄存器。

批量 prefill 路径（`prefill.cu`）默认按 64 token 分块走 WMMA。激活打包为
fragment-major 布局，按 `(chunk, kb, ntile, ks, tl, part)` 索引
（`prefill_pack_wmma_x`、`rmsadd_pack_wh` 与每 warp 8 token 的
`silu_mul_pack`），让每个 lane 读取连续 fragment。Q4_K/Q6_K 投影使用
256 线程共享 B tile 的 WMMA kernel（`q4k_gemm_wmma_sb`、
`q6k_gemm_wmma_sb`；每 block 128 输出行、8 warp 共享 B tile），Q4_K
gate/up 融合为 16 warp 共享 B 的 `q4k_gate_up_wmma_sb`，大尺寸 Q4_K down
在 `grid.x` 上做 4 路 K-split 并由 `prefill_sum4_f32` 归约。因果 GQA
prefill attention 使用共享 Q/K/V/P tile 与 online softmax 的 WMMA kernel
（`attention_prefill_gqa_h64_wmma`）。prefill workspace、KV cache 和
scratch 缓冲在分配时预分配、引擎内缓存并清零；`preload` 预热 embedding
行 kernel。BSP 侧 `wait_fence_ge` 改为带超时的紧凑自旋，不再退化到
500 us `usleep` 轮询，消除了相邻 dispatch 的等待延迟。RoPE 与因果 GQA
prefill attention 输出仍与逐 token 解码一致。异步 staged 提交为每个
dispatch 的 kernarg 槽位做缓存写回/失效并带 release 屏障，在飞窗口限制
为 96（适配 32 KiB CP 环），修复了此前 prefill 结果随轮次漂移、偶发
`unspecified launch failure` 以及长序列挂死的问题（最终构建已将 CP 环扩至
64 KiB 并把在飞窗口上限提升到 2048，改由 BSP 环满保护等待，见 §6.4.1）。

同板同模型的非 prof 511 token prefill 实测（`/bin/kllm /llama.gguf
--raw -n 1 --ctx 1024 --temp 0 --ignore-eos --quiet --cubin
/models/kllm_ops.cubin < prompt512.txt`）：**prefill: 511 tokens in 59.5 ms
（8586.07 tok/s）**，下一 token 为 ` The`（同一构建较早运行 60.7-60.8
ms）。对照同 GGUF 在 Linux 上 Vulkan RADV 的 `llama-bench`（`-ngl 999
-fa on -p 512 -n 0`）：同轮实测 **7994.39 ± 0.00 tok/s**（较早参考运行
8175.8 ± 339.4 tok/s），EwokOS kllm 已超过实测 Linux pp512 吞吐
（约 1.07 倍）。本次构建产物：`kllm` md5
`3ecf9e759f6e8513b304f79936a894b2`、`kllm_ops.cubin` md5
`b6dbea613dca0abd504cd928ca6efee6`。

较早构建上的预热运行（`KLLM_WARMUP=8`：先对同一 prompt 跑一次 prefill +
8 token decode 再 `reset`，随后再计时）中 `Count` 提示词 120 token greedy
实测（ctx 512）：prefill 2 token 为 **8.7 ms（229.52 tok/s）**，decode
120 token 为 **489.9 ms（244.96 tok/s，4.08 ms/token）**，输出文本与预期
一致（`ing the number of times a word appears in a text can be a useful
task, ...`）。该旧构建产物为 `kllm` md5
`8eb7dc044039b5d6405f891a8c3167dd`、`ops.gfx1151` md5
`fb2b73e91ba891a32d8147ab1264a244`；其按 Orin §7.1 场景的散文/代码/复述
回归（均先 `KLLM_WARMUP=8` 预热；代码场景 prompt 为 "Write a Python
function that checks whether a number is prime."）：

| 场景 | prompt tok | prefill ms | prefill tok/s | decode tok | decode ms | decode tok/s | decode ms/token |
|---|---:|---:|---:|---:|---:|---:|---:|
| 散文（`-n 96 --ctx 512`） | 35 | 8.6 | 4071.19 | 96 | 397.5 | 241.51 | 4.14 |
| 代码（`-n 96 --ignore-eos --ctx 512`） | 33 | 8.5 | 3861.91 | 96 | 389.3 | 246.61 | 4.06 |
| 复述（`-n 64 --ignore-eos --ctx 512`） | 37 | 9.2 | 4021.30 | 64 | 262.1 | 244.21 | 4.09 |

三个场景的完整输出均与逐 token 解码基线逐字符一致。decode 随板卡时钟
状态波动约 ±0.5%（该旧构建产物见上）。

#### 6.4.1 2027-01-01 默认构建收口：1B/3B 正确性修复与 decode/prefill 提速

本轮修正的根因与优化：

- 修复 `q6k_gemm_wmma_sb` 共享 B tile 加载步长越界（1B/3B 批量 prefill
  错值的根因之一）；修复 `gqa_decode` h64 分支缺 `return` 导致同一层同时
  启动两套 attention kernel。
- 输出头改为融合单核 `head_fused_argmax_q6k16`（RMSNorm + packed Q6_K
  head GEMV + argmax + 下一 token embedding 反量化），消除两核竞态与中间
  往返；3B packed head 路径从 `cols<=2048` 扩展到 `cols<=3072`。
- decode 快速路径：`DenseEngine` 清除 strict order 后，非严格 dispatch
  跳过每 kernel 的全局 `ACQUIRE_MEM`（保留 partial flush / release fence，
  `KLLM_DECODE_INV=1` 可回退完整失效）；prefill 仍逐核 INVALIDATE，默认
  由严格 WAIT 顺序切换为异步提交（`KLLM_PF_STRICT=1` 回退严格顺序）。
- prefill：`q4k_gate_up_silu_wmma_sb` 融合 gate/up+SwiGLU 设默认；
  `q4k_gate_up_silu_wmma_sb` 的 `blockIdx` 改为 token chunk 快维以提升
  权重 L2 复用；Q6_K down 投影使用 split-K=2 + `prefill_sum4_f32` 归约。
- QKV 宽加载核 `q4k_qkv_norm_rope_w` 的默认启用范围从 `cols==3072` 扩展
  到 `cols<=3072`，1B（2048）也走宽 `uint4` 权重路径。
- BSP CP 命令环 32 KiB → 64 KiB；kuda in-flight 窗口上限 96 → 2048，
  改由 BSP 环满保护等待，减少 decode 批次边界整批等待气泡。

最终默认构建（无环境变量；板端 `/etc/x/kllm` + `/models/kllm_ops.cubin`）
与同轮 Linux llama.cpp Vulkan RADV 实测：

| 模型 / 项目 | EwokOS kllm 默认构建 | Linux 同轮实测 |
|---|---:|---:|
| 1B `Count` decode 120 | **248.62 tok/s**（482.7 ms，4.02 ms/token） | 241.75 ± 0.92（`-p2 -r10`）；240.08 ± 2.61（`-p512 -r3`） |
| 3B `Count` decode 120 | **101.69 tok/s**（1180.0 ms，9.83 ms/token） | 98.15 ± 0.28（`-p2 -r5`）；98.08 ± 0.34（`-p512 -r3`） |
| 1B prefill 511 | **51.3 ms / 9965.09 tok/s** | pp512 8176.22 ± 107.57 |
| 3B prefill 510 | **143.9 ms / 3543.81 tok/s** | pp512 3090.98 ± 9.78 |

1B decode 已超过此前历史最高 247.3 tok/s。正确性复验：1B/3B `Count`
120-token 正文分别与 CPU 参考实现逐字符一致（544 / 433 字符）；1B/3B
511/510-token prompt 输出与严格 prefill 基线逐字符一致。最终部署产物：
`kllm` md5 `9bf61bdde4cf52e3a19bc987fca562e7`、`kllm_ops.cubin` md5
`14500fe427ebeb27f1aeb51cc9db8a96`。

AMD 官方对标口径说明：AMD Ryzen AI Max+ 395 官方博客中
Llama-3.2-3B-Instruct Q4_K_M 的 LM Studio 对比图只公布相对倍数（对比
Intel Core Ultra 7 258V / Arc 140V：Tokens/s 最高 2.1×，TTFT 最高 4×，
AMD TTFT 约为 Intel 的 25.3%），未公布该模型绝对 tok/s；同模型绝对吞吐
对比采用同 GGUF、同量化的 CPU 参考与同板 Linux llama.cpp Vulkan 实测。

### 6.5 Linux vLLM 基准

同板 Ubuntu Linux（kernel 7.0.0-48、ROCm 10.1、Python 3.14.4、
vLLM 0.35.0+rocm101、torch 2.13.0+rocm10.1.0）上，用转换后的 bf16 HF 模型
（`/home/tony/models/llama32-hf`，2.4 GiB），设置 `max_model_len=512`、
`gpu_memory_utilization=0.6`，默认 V1 inductor + graph capture
（`enforce_eager=False`）在 `Count` 提示词上 greedy 生成 120 token，实测
**1332.1–1332.5 ms = 90.06–90.08 tok/s（11.10 ms/token）**，输出正常
（`ing the number of times a word appears in a text can be a useful task, ...`）。
`enforce_eager=True` 为 85.6 tok/s；vLLM GGUF 插件路径
（`quantization="gguf"`）仅 28.6 tok/s 且输出退化，不计入，因此 Linux 最佳
基准为 **90.1 tok/s**。PyPI 的 SGLang 0.5.10.post1（2026-12-24 测）可导入
但无法在 gfx1151 启动，因为依赖 CUDA 编译的 `sgl_kernel` 扩展（无 ROCm
wheel）；官方另有 `rocm/sgl-dev:*-gfx1151*` 容器通道，不走 wheel（本板
未测）。相比之下，
EwokOS 的 SGLang 子集已在本板真 GPU 上运行且 GUI 保持存活（6.7）。

GGUF 转 HF 时必须撤销 llama.cpp 对 `attn_q`/`attn_k` 的交错 RoPE 行排列
（`reshape(nh, head_dim/2, 2, in)` 后 `transpose(0,2,1,3)`），否则即使形状正确
文本也会退化；修正后 vLLM 与 kllm 输出一致。EwokOS 上的 kllm 预热 247.3 tok/s
是 Linux vLLM 指标的 **2.73-2.75 倍**。

### 6.6 在线调优核实与平台上限

gfx1151/Strix Halo 的在线资料（kyuz0 toolboxes、strixhalo.wiki、epheo
ROCm 笔记、soothill 引擎对比、libstrix）推荐：ROCm 环境变量
（`TORCH_ROCM_AOTRITON_ENABLE_EXPERIMENTAL=1`、
`HIP_FORCE_DEV_KERNARG=1`、`ROCBLAS_USE_HIPBLASLT=1`、
`FLASH_ATTENTION_TRITON_AMD_ENABLE=TRUE`）、`--dtype float16`、Triton
attention、`tcmalloc`、CPU/GPU 性能档、内核参数 `amd_iommu=off` + GTT
上限，以及 llama.cpp 的 Vulkan/RADV。同板同 120 token greedy `Count`
实测：

- vLLM 0.35 bf16 基线：90.06-90.08 tok/s；ROCm 环境变量组合：
  89.80-89.81；`dtype=float16`：89.83-90.16；`TRITON_ATTN`：
  90.21-90.28；`max_num_seqs=1`：**90.36-90.40**（vLLM 最佳）；关闭
  prefix caching：89.87-90.00；tcmalloc 预加载：89.95-90.06；CPU
  governor `performance`：90.04-90.07；GPU DPM `high`：90.10-90.16。
- vLLM AWQ 4-bit（`casperhansen/llama-3.2-1b-instruct-awq`、
  `VLLM_USE_TRITON_AWQ=1`、`max_num_seqs=1`）：2909.4-2910.1 ms =
  41.24-41.25 tok/s，Triton AWQ 路径低于 bf16。
- 同一 GGUF（`/home/tony/q4o/models/llama.gguf`）在 llama.cpp Vulkan
  RADV 上（`/home/tony/llama.cpp/build-vk/bin/llama-bench`，`-ngl 999
  -fa on -p 2 -n 120`，`RADV STRIX_HALO`、KHR_coopmat、int dot 已启用）：
  pp2 449-461 tok/s，**tg120 244.50-244.83 tok/s**（线程 6/8/16/32、
  `RADV_PERFTEST=nogttspill`，波动 ±0.15）。这是同权重同量化下实测
  Linux 最高 decode 指标。
- 待补对照：官方 `rocm/sgl-dev:*-gfx1151*` 镜像 +
  `--attention-backend triton`，同一 `Count` 提示词 greedy 120 token，
  作为 Linux 侧第二个引擎基线（比 90 tok/s 的 vLLM 更值得对比；本板
  未测，不计入当前结论）。
- 当前 `/proc/cmdline` 未启用 `amd_iommu=off`；在线报告该重启级配置对
  tg 影响 <2%、对访存读约 6%，本次未改动。

Linux vLLM 最佳为 90.4 tok/s（kllm 预热 247.3 tok/s 为其 2.735 倍），
跨引擎平台实测最佳为 llama.cpp Vulkan **244.8 tok/s**；kllm 预热
247.3 tok/s 为其 **1.010 倍**，kudacc 超过平台最佳的目标已达成。

### 6.7 GUI 共存下的框架栈：g2dd 传输 KUDA

上文的原生 `llm`/kllm 独占打开 GPU（测试 init 不启动 `g2dd`）。
PyTorch/vLLM/SGLang 框架栈则改走 GUI 守护进程：`libs/kuda` 用
`make KUDA_BACKEND=backend_g2d`（`src/backend_g2d.c`）构建第二个后端
变体，通过 `G2D_DEV_CNTL_CL_DISPATCH_KARG` 动词经 g2dd 的 CL 通道派发，
不再重新初始化硬件。计算与渲染共享 g2dd 从启动起持有的 MES 队列；
`kuMemAlloc` 返回由内核 `sys_dma` 池（`dma_alloc`）支撑的客户端虚拟
地址，后端在派发前把每个指针解析到物理基址，
守护进程把物理基址映射进 GART。fence 等待挂在定时器上，空闲 g2dd 保持
约 0% CPU。

构建/运行：

- `make -C hardwares/amd/strix.halo/system/libs/kuda KUDA_BACKEND=backend_g2d`
  产出的 `libkudabsp.a` 会把 `_torch` 从可移植 CPU 模拟运行时切换到真实
  硬件派发（`projects/Python/3.12/Makefile` 在链接期按能力探测；无 BSP
  的构建不受影响）。
- 客户机通过 `TORCH_KUDA_IMAGE` 加载同一份 `/lib/kuda/ops.gfx1151`
  镜像；小规模逐元素算子仍走 CPU 快路径。

板级验证（GUI 存活，xserverd 运行中，32 核全部 93-99% 空闲）：

- torch 报告设备 `AMD Radeon 8060S (gfx1151, Strix Halo)`；ones(256)
  矩阵乘精确（min=max=256），5 次 matmul-256 共 0.084 s。
- SGLang 子集 39 用例套件在真 GPU 上通过：`Ran 39 tests in 0.939s OK`。
- 计算前后 g2dd 均为 0% CPU、3 线程、休眠态——计算路径无负载回归。

后续一轮 —— 端到端 generate 已在同一块板上验证。vLLM/SGLang 的 loader
把 GGUF 权重分块流式装入 device-only 的 torch storage
（`torch._kuda_upload_at`），KV cache 与 rope 表常驻设备
（`zeros_device`）；`backend_g2d` 的设备内存已从 GUI 的 shm 窗口切换到
内核的 `sys_dma` 池（`dma_alloc`，容量 = `kernel.conf contig_phy_range`，
本板 8G，更大模型可上调至接近板载 RAM）。真实的 ~800MB Llama-3.2-1B
GGUF（`/llama.gguf`）加载约 28s，`Count` 的 greedy decode 与 §6.5 的
Linux vLLM 参照一致；`sglang.launch_server --model-path /llama.gguf
--device cuda` 经 HTTP 对外服务：`/health`、`/get_model_info`、
`/generate` 以宿主→真机方式验证，24 token 的 `/generate` 与参照续写
逐字一致，连续三次请求返回相同文本。python3 进程保持 43MB 堆 /
2MB shm —— 约 1.1GB 的权重+KV+rope 全在 sys_dma —— GUI 全程存活。
本轮产物：`_torch.so` md5 `03d77894affecab954de0df4ef539350`、
`vllm/model_executor/loader.py` md5 `58b70ff9cc6fe4656c2b10724bc8bd56`
（在旧拼写 `attn_o.weight` 之外补映射 llama.cpp 标准的
`attn_output.weight` GGUF 拼写）。

MES 每次启动只接受一次队列建立：更换 g2dd 二进制需要重启，不能热重启。
本次验证产物：`g2dd` md5 `23b5880ee8ed3522dfebb6a3eb5572b2`、
`_torch.so` md5 `5acd11f5075dc48c89ceb83adc6f519f`、`ops.gfx1151` md5
`fb2b73e91ba891a32d8147ab1264a244`。

## 7. 产物与验证

- 每个性能数字都要同时记录 `kernel.elf`、`initramfs.img`、`root_x86.img`
  与 `ops.gfx1151` 的哈希。
- 修改 BSP、GART 或算子镜像后重跑 `kuda_op_check`。
- `tools/tco_guard.c` 可构建可选硬件看门狗，用于无人值守测试启动；
  测试 init 未结束时由 FCH TCO 复位板卡。
- GPU 镜像可从 `ops_all.cu` 复现；源码或镜像哈希变化会使跨版本比较失效。

## 8. 问题排查

### 8.1 构建

- 找不到 `x86_64-elf-*`：使用本板的 `build.sh`，它选择原生编译器，只
  改预定义 OS 宏。
- 缺 `libkudabsp.a`：确认 `bsp` 已安装后重新执行 `./build.sh system`。
- 镜像构建输出 “prebuilt”：安装或构建 `kudacc`，或给 image 目标显式
  传 `KUDACC=`。

### 8.2 GPU 初始化

- `MES set_hw_rsrc failed` 或 `kiq timeout`：本次启动已经冷初始化过 GPU。
  独占直连路径（`backend`）每个启动只跑一个 LLM/测试进程，切换配置要
  重启；g2dd 传输后端（6.7）由 g2dd 持有冷初始化，计算客户端可自由
  来去——但更换 g2dd 二进制本身仍需重启。
- `set_resources ok=0` 是该固件的已知非致命结果。
- 映射大量张量后失败：检查 GART 容量、`GART_FRAG` 与其他 GPU 客户端映射。

### 8.3 启动 / rootfs

- init 前 panic：确认 `ROOTFS.IMG` 是 16 MB bootstrap，而不是完整盘镜像。
- 只进 shell 没有完整 profile：检查 `/etc/kernel/kernel.conf`，以及 p2
  是否为 ext3（创建时使用 `-I 128`）。
- 无显示：改用 GOP/VGA 控制台；DCN 交接需要有效的 GOP 帧缓冲。

### 8.4 LLM

- `cannot parse GGUF: --prof`：`--raw` 会把下一个参数当模型路径，模型
  必须紧跟 `--raw`。
- 输出乱码：核对 `ops.gfx1151` 与仓库镜像一致，并重跑 `kuda_op_check`；
  不支持旧镜像配新引擎。
- decode 异常偏低：确认没有开 `--prof`，并检查 `GART_FRAG` 是否偏离默认 4。

## 参考

- 本机目录下的 `README.md`。
- `docs/wiki/28-kuda.zh.md` §28.6（g2dd 传输 KUDA 路径详解）。
- `docs/benchmark/q8b-kuda-step-by-step.zh.md`（Q8B 同结构文档）。
- `docs/benchmark/orin-nano-step-by-step.zh.md`（Orin Nano 同结构文档）。