# 30 KUDA 上的 vLLM：vLLM 兼容的推理服务子集

> 语言: [English](30-vllm.md) | **中文**

**重大节点。** EwokOS 现在能在设备上运行 vLLM 兼容的推理*与服务*栈：
`projects/vLLM` 交付了带 paged KV 块与 continuous batching 的离线 `LLM`
引擎，外加一个 OpenAI 兼容的 HTTP 服务器，构建在
[PyTorch 子集](29-pytorch.zh.md)与 [KUDA 计算层](28-kuda.zh.md)之上。
这是整个栈的**服务框架级**消费者：`projects/llm` 证明了 KUDA 上手写的
量化 decode；`projects/PyTorch` 带来了框架级 tensor API；而这次移植之后，
围绕它们的*引擎* —— 调度、paged attention 块、离线批处理 API 与 OpenAI
端点 —— 跑在了 EwokOS 上。它继承 torch 子集与后端无关的 dispatch：目前
在 QEMU `virt` 的 CPU 模拟器上验证；在板卡上同一份代码加载 KUDA BSP 算子
镜像 —— GA10B 的 `ops.cubin` 已覆盖全部 dispatch kernel，Adreno 690 的
`ops.q8b` 覆盖 LLM 形态算子子集、其余逐算子回退 CPU。服务栈已随
SGLang 子集的上板验证（[34](34-sglang.zh.md)）在 8gen3 真机以可移植
CPU 模拟后端运行——并在 AMD Strix Halo（Radeon 8060S，gfx1151）上以
BSP 链接构建经 `TORCH_KUDA_IMAGE` dispatch 真实 GPU kernel，经 g2dd
CL 通道与存活的 GUI 共存（[28.6](28-kuda.zh.md)）。

## 30.1 移植了什么（以及没移植什么）

这**不是**把上游 vLLM vendored 进来：上游的 PagedAttention CUDA 内核、
FastAPI/uvicorn 异步服务、Ray 分布式运行时和几十种模型架构放不进一个
静态微内核用户态。移植改为在 torch 子集之上用纯 Python 重写 vLLM API 的
*服务面*：

| 层 | 产物 | 职责 |
|---|---|---|
| 离线 API | `vllm.LLM`、`SamplingParams`、`RequestOutput` | 熟悉的 `LLM(...).generate/.chat` 入口 |
| 引擎 | `vllm/engine`（`llm_engine`、`scheduler`、`block_manager`、`sequence`） | continuous batching、paged KV 块、copy-on-write fork、前缀缓存 |
| 模型执行器 | `vllm/model_executor`（`loader`、`layers`、`llama`） | GGUF/HF/npz 加载，torch 上的稠密系 forward（llama/gemma/phi3 特征） |
| 服务 | `vllm/entrypoints/openai`（`api_server`、`protocol`） | 标准库 `ThreadingHTTPServer`，`/v1/models` + `/v1/completions` + `/v1/chat/completions`（SSE） |

承诺面：`LLM.generate/.chat`、`SamplingParams`（`n`、`temperature`、
`top_p`、`top_k`、`max_tokens`、`stop`、`seed`、`presence_penalty`、
`frequency_penalty`、`repetition_penalty`、`ignore_eos`）、
`LLMEngine.add_request/step/abort_request`、带引用计数物理块与并行采样
CoW fork 的 paged 块管理器、可选前缀缓存、GGUF（llama/mistral/qwen2/
qwen3/gemma/gemma2/phi3）/ HuggingFace safetensors / npz 加载，以及上述
OpenAI 路由 ——
`"stream": true` 时以 `data: [DONE]` 收尾的 SSE 流式返回。

有意的偏差（完整表见
[`projects/vLLM/README.md`](../../projects/vLLM/README.md)）： 仅稠密系
模型（llama/mistral/qwen2/qwen3/gemma/gemma2/phi3 特征，对齐 projects/llm
的架构表；hybrid/MoE 架构拒绝加载）；paged 块上的参考 attention（KUDA 承担 linear/norm/激活算子，而非
融合 PagedAttention 内核）；fp32 计算 + **仅权重**的 Q4_K/Q6_K 块；单进程
单线程；有 continuous batching 但无 chunked prefill 与投机解码；
greedy/top-k/top-p 采样但无 beam search、logprobs 与 guided decoding；
标准库 HTTP 服务器但无 FastAPI/异步引擎。不支持的字段抛 `TypeError`，
不支持的架构抛 `ValueError` —— 绝不静默算错。

## 30.2 引擎与 KUDA 如何配合

模型 forward 是用 torch 子集的 `nn`/`functional` 面搭出的 `LlamaModel`
（RMSNorm、Linear、GQA attention、RoPE、SiLU/GeGLU MLP）。gemma 的
embd·√E 缩放、(1+w) 范数与 logit softcap，gemma2 的 post-norm 与
query_pre_attn_scalar 缩放，以及 phi3 的融合投影，都是同一张图上的
特征开关（融合张量在加载时按字节拆分）。每个被覆盖的 torch
算子都按 [29.2](29-pytorch.zh.md) 的方式经 KUDA dispatch；引擎在其外围
补上*调度*：

- **Paged KV cache。** 每个序列持有把逻辑块映射到引用计数物理块的块表；
  并行采样（`n > 1`）以 copy-on-write 共享 fork 序列，前缀缓存让拥有公共
  前缀的请求复用块。
- **Continuous batching。** 调度器在一次 `step()` 里混合 prefill 与
  decode（FCFS，受 `max_num_seqs` / `max_num_batched_tokens` 约束），新请求
  无需等其他请求结束即可加入运行中的 batch。
- **量化权重。** 行长为 256 倍数的 GGUF Q4_K/Q6_K 层投影保持为原始 ggml
  super-block；`torch.linear` 把它们 dispatch 到 KUDA 的
  `q4k_gemv`/`q6k_gemv` 内核（与 `projects/llm` decode 用的是同一批块）。
  其余权重反量化为 fp32。attention 输出投影的两种 GGUF 拼写 —— llama.cpp
  标准的 `attn_output.weight` 与较旧的 `attn_o.weight` —— 都映射到
  `self_attn.o_proj.weight`。
- **设备常驻加载。** 在 KUDA 设备上，loader 把 GGUF 张量按行分块流式装入
  device-only 的 torch storage（[29.2](29-pytorch.zh.md)，
  `torch._kuda_alloc` + `_kuda_upload_at`），几百 MB 的权重全程不经过
  进程堆；KV cache 与 rope 表直接在设备上分配（`zeros_device`）。在
  Strix Halo 的 g2d 后端上，这块设备内存即内核的 `sys_dma` 池
  （[28.6](28-kuda.zh.md)），容量由 `kernel.conf contig_phy_range`
  决定 —— 模型容量随设备内存扩展，而非受限于堆。
- **服务并发。** HTTP 服务器的全局锁按**每个引擎 step**持有，而非按请求：
  HTTP 线程并发地解析/序列化，但每次 `engine.step()` 都串行执行，因为
  torch 子集与 KUDA context 都是单线程的。并发请求因此通过同一个 batching
  调度器交错各自的 decode token。

## 30.3 构建与运行

```sh
# 在仓库根目录：PyTorch stage libtorch.a/torch.h，vLLM stage gguf/tok 库
# 并安装 vllm 包；随后各自驱动 python 移植的 torch-ext/vllm-ext 目标，
# 把 _torch/_vllm 链接成 dlopen 的 .so 装进 lib-dynload。python 自身
# 只构建纯解释器。
make -C porting.qemu/system ARCH=aarch64 HW=virt projs PyTorch vLLM Python
make -C porting.qemu/system ARCH=aarch64 HW=virt sd

# guest 内
python3 /data/test/vllm/run_all.py        # 67 个测试（引擎 + 量化 + 架构变体）
python3 /lib/python3.12/site-packages/vllm/examples/generate.py MODEL --device kuda
python3 -m vllm.entrypoints.openai.api_server --model MODEL --port 8080
```

OpenAI 入口以**模块**方式启动，而不是 `vllm` shell 命令：EwokOS 只 exec
ELF 镜像（没有 `/bin/sh`，不支持 shebang），所以
`python3 -m vllm.entrypoints.openai.api_server` 就是入口 —— 与上游 vLLM
的启动方式完全一致。从另一台机器把 OpenAI 兼容客户端指向 guest 的
`http://HOST:8080/v1` 即可。

## 30.4 验证

- **torch C 自测**：109 条已知值断言，含 Q4_K/Q6_K 反量化、量化 linear 的
  CPU↔KUDA 等价性与 device-only 存储检查。
- **vLLM 宿主套件**：82 个 unittest 用例 —— paged 块管理器（CoW、前缀
  缓存）、continuous-batching 调度器、采样器、GGUF/HF/npz 加载器与
  tokenizer（含 `attn_output`/`attn_o` GGUF 拼写回归）、Q4_K/Q6_K 量化
  linear 与保持量化的 GGUF 加载、gemma/gemma2/phi3 架构变体（特征配置、
  跨格式权重一致、softcap/post-norm logits、chat 模板）、设备常驻套件
  （分块设备上传、设备量化 linear、`zeros_device` KV/rope、设备到设备的
  CoW 块拷贝、device-only 操作数上的算子），以及 cpu 与
  kuda 上对照纯 Python 参考 forward 的端到端 generate。
- **OpenAI 协议（宿主）**：`scripts/test_openai.sh` 驱动真实子进程服务器 ——
  models、chat/completions 非流式 + SSE、greedy 确定性、stop 字符串、
  usage 算术、并发 batching、400/404 处理与客户端提前断连后的存活
  （13 项检查）。
- **Guest（QEMU virt）**：`/data/test/vllm` 67 OK、`/data/test/pytorch`
  23 OK、`/data/test/python` 119 OK。OpenAI 服务器另经 QEMU user-net
  hostfwd 以宿主→guest 方式验证（`/v1/models`、chat 非流式、
  chat/completions SSE）。
- **真实 GPU 真机（Strix Halo，gfx1151）**：真实的 ~800MB Llama-3.2-1B
  GGUF 完整设备常驻装入 `sys_dma` 内存，greedy decode 与原生 Linux vLLM
  参照逐 token 一致；python3 堆保持 43MB，GUI 全程存活。SGLang 子集在板上
  经 HTTP 对外服务同一引擎（[34](34-sglang.zh.md)）。

Guest 回环 HTTP *客户端*受 EwokOS TCP 栈限制（无 `getsockname`、无临时
`bind(0)`、connect 完成前非阻塞 send 返回 `EAGAIN`），因此 guest 侧的
OpenAI 验证采用宿主→guest 方式；服务器本身通过跳过这些不支持查询的
`server_bind` 绑定确定的 host:port。

## 30.5 这个节点为什么重要

- **微内核上的服务框架。** `from vllm import LLM` 与 OpenAI 兼容端点如今
  跑在一个没有 Linux、没有 glibc、没有 C++ 运行时、没有动态加载器的
  OS 上 —— 引擎是静态 C torch 核心之上的纯 Python。
- **完整 AI 栈的组合。** KUDA（计算）→ PyTorch（框架）→ vLLM（服务）是
  三个可复用的层；跑 MLP demo 的同一份 `torch` 代码如今支撑起一个 batching
  推理服务器，并且无需改源码即继承 KUDA 现有与未来的全部 BSP。
- **标准格式、标准 API。** GGUF / HuggingFace safetensors / npz 权重与
  OpenAI HTTP 契约意味着：在别处导出的模型、为上游 vLLM 编写的客户端，
  都能原样对接 EwokOS。

---

底层框架见 [29 KUDA 上的 PyTorch](29-pytorch.zh.md)，计算层见
[28 KUDA](28-kuda.zh.md)；下一个服务消费者 [34 SGLang](34-sglang.zh.md)
直接在本子集之上构建其 RadixAttention 前缀缓存与缓存感知调度器。
不熟悉的缩写见[术语表](99-glossary.zh.md)。