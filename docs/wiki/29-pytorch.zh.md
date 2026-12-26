# 29 KUDA 上的 PyTorch：推理优先的 torch 子集

> 语言: [English](29-pytorch.md) | **中文**

**重大节点。** EwokOS 现在能在设备上运行 PyTorch 兼容的 tensor/nn API：
`projects/PyTorch` 交付了一个推理优先的 `torch` 子集，其算子经
[KUDA](28-kuda.zh.md)（CUDA 兼容计算层）dispatch，跑在
[CPython 3.12 移植](https://github.com/MisaZhu/ewokos.projects/tree/main/python)
之上。这是 KUDA 的第一个*框架级*消费者：此前该层的算子集服务于手写的
LLM decode 循环（`projects/llm`）；而这次移植之后，普通的 `torch` Python
代码 —— tensor、`nn.Module`、`state_dict`、`torch.save`/`torch.load` ——
可以原样在 EwokOS 上运行。dispatch 与后端无关：在没有 BSP 的机器（如
QEMU `virt`，本子集在 CPU 模拟器上验证）上加载内置的 CPU 模拟器算子镜像；在板卡上
经 `TORCH_KUDA_IMAGE` 加载 BSP 镜像 —— GA10B 的 `ops.cubin` 已覆盖子集
dispatch 的全部 kernel，Adreno 690 的 `ops.q8b` 覆盖 LLM 形态的算子子集，
其余按文档化契约逐算子回退 CPU。torch/vLLM 栈已随 SGLang 子集的上板
验证（[34](34-sglang.zh.md)）在 8gen3 真机以可移植 CPU 模拟后端运行——
并在 AMD Strix Halo（Radeon 8060S，gfx1151）上以 **BSP 链接构建经
`TORCH_KUDA_IMAGE` dispatch 真实 GPU kernel**，经 g2dd CL 通道与存活的
GUI 共存（[28.6](28-kuda.zh.md)）。

## 29.1 移植了什么（以及没移植什么）

这**不是**把上游 PyTorch vendored 进来：上游的 autograd 引擎、dispatcher、
ATen 内核群和 C++ 运行时放不进一个静态微内核用户态。移植改为用三层薄实现
重写 torch API 的*推理面*：

| 层 | 产物 | 职责 |
|---|---|---|
| C 核心 | `libtorch.a`（`libs/torch`） | tensor 生命周期/视图、可移植 CPU 算子、KUDA context/module/memory 胶水、算子→kernel dispatch 表 |
| CPython 扩展 | `_torch`（`module/torchmodule.c`） | dlopen 的 `.so`，装在 lib-dynload（由 PyTorch 驱动 python 移植的 `torch-ext` 目标构建）；tensor、工厂函数、索引、归约、激活 |
| Python 包 | `torch/`（`__init__.py`、`nn.py`、`functional.py`、`_io.py`） | 熟悉的 `torch` / `torch.nn` / `torch.nn.functional` 面、`nn.Module` 树、npz save/load |

承诺面：`tensor/zeros/ones/empty/full/arange`、shape/dtype/device 元数据、
切片与整数索引、`reshape/view/transpose/t/cat`、`+ - * /` 与比较、
`sum/mean/max/min/argmax`、`exp/log/sqrt/abs/neg`、
`relu/silu/gelu/tanh/sigmoid/softmax`、`mm/matvec/linear`、
`layer_norm/rms_norm`、`nn.Linear/LayerNorm/RMSNorm/ReLU/GELU/SiLU/
Flatten/Sequential`、`Module.to/cpu/cuda/state_dict/load_state_dict`、
`torch.save/load`（npz），以及映射到 KUDA 的 `torch.cuda` shim
（`is_available`、`get_device_name`、`.to("kuda")`）。

有意的偏差（完整表见
[`projects/PyTorch/README.md`](../../projects/PyTorch/README.md)）：
无 autograd（`no_grad` 是直通，`is_grad_enabled()` 恒 `False`）；计算 dtype 仅
`float32` 与 `int64`，另有**仅权重**的 `q4_k`/`q6_k` 量化 blob dtype
（由 `linear` 消费、`dequantize()` 展开）；save/load 是 **`.npy` 成员组成的
npz zip，绝不用
pickle**；RNG 是确定性的移植友好生成器；`gelu` 为 tanh 近似；未覆盖的算子
显式回退 CPU 路径，绝不静默误算。

## 29.2 KUDA 如何承载算子

tensor 默认是 host-master：数据住在进程内存里，device 标签只选择执行路径。
这类 tensor 上一次 KUDA dispatch 的算子是同步的 上传 → `kuLaunchKernel` →
下载 往返，跑在已加载的算子镜像上（无 BSP 机器用内置 CPU sim 描述符，板卡用
BSP 镜像）；`.to(device)` 重打标签并克隆。

面向模型规模的数据还有 **device-only 存储**模式：storage 携带 `data=NULL`
加一个 KUDA 设备指针，字节只住在设备内存里 —— 在 Strix Halo 的 g2d 后端上
即内核的 `sys_dma` 池（容量由 `kernel.conf contig_phy_range` 决定），而非
进程堆。vLLM/SGLang 的 loader 用 `torch._kuda_alloc` / `_kuda_upload_at` /
`_kuda_free` / `_kuda_download_rows` 与 `torch.from_device` 把 GGUF 权重
分块流式上传进设备内存，并让 KV cache 与 rope 表常驻设备
（`zeros_device`）。device-only tensor 上的算子直接对常驻 buffer 发起
launch，不再重复上传权重字节；面向 host 的路径（`contiguous`、逐元素访问）
按需物化。模型大小从此受限于设备内存，而不是进程堆。

dispatch 表把
`add/mul` 映到 `vec_add/vec_mul`、`mm` 映到 `gemm`、`matvec/linear` 映到
`gemv/gemm`、`softmax/layer_norm/rms_norm/gelu/silu/argmax` 映到各自的融合
kernel —— 与在 Adreno 690 上驱动 LLM decode 的是同一族算子
（[28.5](28-kuda.zh.md)）。仅权重的 `q4_k`/`q6_k` tensor（经
`torch.frombuffer(raw, dtype=torch.q4_k)` 包裹的原始 ggml super-block）
对逐元素算子不透明：`linear` 把它们 dispatch 到
`q4k_gemv`/`q6k_gemv` 内核，`t.dequantize()` 把它们展开为 fp32 ——
与 `projects/llm` decode 用的是同一批块，如今藏在 torch API 之后。

一个链接契约细节：`libkuda.a` 单独只带**弱符号的空** sim 模块描述符；强的
68 kernel 表住在 ops 的 C twin 里。在没有 BSP 的机器（如 `virt`）上，
`libtorch.a` 因此自己编译这些 twin（`-x c -DKUDA_SIM`），让强描述符在链接时
胜出 —— 与 `projects/llm` 对其 BSP 库用的是同一契约。

## 29.3 构建与运行

```sh
# 仓库根目录：stage libtorch.a/torch.h、安装 torch 包，然后驱动 python
# 移植的 torch-ext 目标，把 _torch 链接成 dlopen 的 .so 装进 lib-dynload。
# python 自身构建保持原样。
make -C porting.qemu/system ARCH=aarch64 HW=virt projs PyTorch Python
make -C porting.qemu/system ARCH=aarch64 HW=virt sd

# guest 内
python3 /data/test/pytorch/run_all.py                          # 23 个测试
python3 /lib/python3.12/site-packages/torch/examples/mlp.py    # 固定权重 MLP
```

`examples/mlp.py` 用固定权重搭一个 `LayerNorm → Linear → ReLU → Linear`
网络，经 `state_dict` 加载，把 cpu 与 kuda 的输出和手算的纯 Python 参照
对拍（容差 1e-4）。

## 29.4 验证

- **C 自测**：109 条已知值断言，含 CPU↔KUDA 等价性、Q4_K/Q6_K 反量化 +
  量化 linear 检查，以及 device-only 存储（alloc/upload/download/free）检查
  （`tests/test_torch.c`，宿主 runner `scripts/run_host_selftest.sh`）。
- **Python 套件**：`data/test/pytorch/test_torch.py`，23 个 unittest 用例
  （工厂、索引、归约、nn 往返、npz I/O、cpu↔kuda 等价）—— 宿主 shim 与
  QEMU `virt` guest 均全绿。
- **Demo**：MLP 示例在 `cpu` 与 `kuda` 两个 device 上均 PASS。
- **真机（8gen3，Adreno 690）**：在已运行 torch/vLLM 栈、使用可移植
  CPU 模拟后端的真机上，23 用例客端套件
  （`/data/test/pytorch/run_all.py`）进程内全过（含 cpu↔kuda 等价）；
  2026-12-26 随 vfs/vfsd/sdfsd/shell 修复后与 SGLang 套件一同复测通过
  （[34](34-sglang.zh.md)）。
- **真实 GPU 真机（Strix Halo，gfx1151）**：设置
  `TORCH_KUDA_IMAGE=/lib/kuda/ops.gfx1151` 后，`matmul` 经 g2dd CL
  通道派发到 Radeon 8060S 并返回精确结果（ones(256)² = 256；arange(4)²
  与纯 Python 参考一致）；小 elementwise 算子按文档化契约回退 CPU。
  SGLang 39 用例套件在同一路径上 0.94s 通过，GUI 全程存活
  （[34](34-sglang.zh.md)）。
- **设备常驻 1B 模型（同一块板）**：vLLM/SGLang 子集经 device-only 存储把
  真实的 ~800MB GGUF（Llama-3.2-1B）完整装入 `sys_dma` 设备内存 —— 权重、
  KV cache 与 rope 表全程不进进程堆。greedy decode 与原生参照一致，python3
  堆保持 43MB，GUI 全程存活（[30](30-vllm.zh.md)、[34](34-sglang.zh.md)）。

guest 套件放在独立目录（`/data/test/pytorch`），与 CPython 移植套件
（`/data/test/python`，119 个测试）互不影响。

## 29.5 这个节点为什么重要

- **微内核上的框架 API。** 在一个没有 Linux、没有 glibc、没有 C++ 运行时、
  没有动态加载器的 OS 上，`import torch` 现在可用 —— 整栈是静态 C 加一个
  纯 Python 包。
- **一份源码，多种后端。** 同一份 torch 代码在任何机器上跑 KUDA CPU 模拟器，
  并无源码改动地继承 KUDA 现在与将来的每个 BSP（Adreno 690 GLSL 镜像、
  GA10B cubin、TORQ-Tile RVV）。
- **真实模型的通路。** npz `state_dict` 交换加 nn 模块树，意味着别处训练
  的权重可以导出后在设备上运行；算子集正是已被端侧 LLM decode 证明过的
  那一套。

---

下层实现见 [28 KUDA：CUDA 兼容计算层](28-kuda.zh.md)，构建在其上的服务
引擎见 [30 KUDA 上的 vLLM](30-vllm.zh.md)；不熟悉的缩写见
[术语表](99-glossary.zh.md)。