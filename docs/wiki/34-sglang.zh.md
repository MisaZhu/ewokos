# 34 vLLM 子集上的 SGLang：EwokOS 上的 RadixAttention 服务

> 语言: [English](34-sglang.md) | **中文**

**重大节点。** EwokOS 现在运行着第二个服务框架：`projects/SGLang`
交付了 SGLang 兼容的推理与服务层 —— **RadixAttention** 基数树 KV 前缀
缓存、带 retract 抢占的**缓存感知 LPM 调度器**、`sglang.Engine` 离线
API 与 `python3 -m sglang.launch_server` —— 直接构建在
[vLLM 子集](30-vllm.zh.md)之上，后者又坐在 [PyTorch 子集](29-pytorch.zh.md)
与 [KUDA 计算层](28-kuda.zh.md)上。第 30 章证明了 paged KV 块上的
continuous batching；这次移植补上的是定义上游 SGLang 的特性：跨请求、
跨*对话轮次*的前缀复用（共享基数树），以及围绕它做文章的调度。整个
移植是**纯 Python、没有任何自己的 C 模块**：模型 forward、GGUF/HF/npz
加载器、tokenizer、采样器与序列状态全部从 `vllm` 包导入（依赖方向跟随
归属：SGLang → vLLM → PyTorch → Python）。已在 QEMU `virt`
aarch64 guest 与 8gen3 真机（骁龙 8 Gen 3，Adreno 690）上验证 ——
单元套件与宿主→guest/真机 HTTP 全绿 —— 并在 AMD Strix Halo
（Radeon 8060S，gfx1151）上以**真实 GPU** 验证：BSP 链接的
`_torch.so` 经 `TORCH_KUDA_IMAGE`、走 g2dd CL 通道派发，GUI 持续
渲染 —— 包括一个设备常驻的 1B GGUF 经 HTTP 端到端对外服务。8gen3 的
真机构建链接与 QEMU 相同的可移植 KUDA CPU 模拟后端，
因此该验证覆盖的是真实硬件上的服务面；Adreno BSP 算子镜像仍是
那里 native `llm`/kudacc 栈的计算路径。

## 34.1 移植了什么（以及没移植什么）

这**不是**把上游 SGLang vendored 进来：上游的 GPU radix 内核、
TokenizerManager/Scheduler/DetokenizerManager 多进程 ZMQ 流水线、
前端语言（`sgl.gen`/`select`/`fork`）、投机解码与 TP/DP/EP 分布式放不进
一个静态微内核用户态。移植改为在 vLLM 子集之上用纯 Python 重写
SGLang 的*服务面*：

| 层 | 产物 | 职责 |
|---|---|---|
| 离线 API | `sglang.Engine`、dict 形 `sampling_params` | `Engine(...).generate/.chat`，上游形状的结果，`meta_info.cached_tokens` 报告缓存命中 |
| RadixAttention | `sglang/srt/mem_cache/radix_cache.py` | token id 上的页粒度基数树 + 页池、lock 引用、LRU 驱逐、插入去重 |
| 调度器 | `sglang/srt/managers/scheduler.py` | 缓存感知 LPM/FCFS 准入、chunked prefill、运行数上限、retract 抢占 |
| 服务 | `sglang/srt/entrypoints/http_server.py`、`sglang.launch_server` | 标准库 `ThreadingHTTPServer`；原生 `/generate` + OpenAI 路由，SSE |

承诺面：`Engine.generate(prompt=...)/.generate(input_ids=...)`、
`.chat`、`.flush_cache`、`.get_server_info`；结果为
`{"text", "output_ids", "meta_info": {id, finish_reason, prompt_tokens,
completion_tokens, cached_tokens}}`，其中 `cached_tokens` 报告基数缓存
跳过了多少 prompt token。`sampling_params` 是 dict（`max_new_tokens`、
`temperature`、`top_p`、`top_k`（-1 = 全部）、`stop`、`ignore_eos`、
`presence_penalty`、`frequency_penalty`、`repetition_penalty`、`seed`）。
服务器保持上游的模块形式与默认端口：`python3 -m sglang.launch_server
--model-path PATH [--host H] [--port 30000] [--page-size N]
[--schedule-policy lpm|fcfs] [--disable-radix-cache] ...`，原生路由
`GET /health`、`GET /get_model_info`、`GET /get_server_info`、
`POST /generate`（`"stream": true` 时为累积式 SSE）、`POST /flush_cache`，
外加 OpenAI 路由 `/v1/models`、`/v1/completions`、`/v1/chat/completions`
（增量 SSE）—— 报文整形复用 vLLM 子集的 protocol 助手。

有意的偏差（完整表见
[`projects/SGLang/README.md`](../../projects/SGLang/README.md)）：仅
稠密家族模型 —— llama/mistral/qwen2/qwen3/gemma/gemma2/phi3（继承自
vLLM 子集；hybrid/MoE 架构拒绝加载）；基数树是**页粒度**（`page_size`，
默认 16；取 1 即 token 级），而非上游带 GPU radix 内核的 token 级树；
attention 是 vLLM 子集在 paged KV 上的参考 forward；有 LPM/FCFS +
chunked prefill + retract，但无 overlap schedule 与 DFS-weight；仅
`n = 1`（并行采样被诚实拒绝）；无前端语言、投机解码与结构化输出；
单进程单引擎线程；标准库 HTTP 服务器，无 FastAPI/ZMQ。不支持的
`Engine`/`ServerArgs`/`sampling_params` 字段在构造时抛
`TypeError`/`ValueError` —— 绝不静默算错。

## 34.2 RadixAttention 与缓存感知调度器

vLLM 子集已经把 KV cache 分页；SGLang 的贡献是用一棵树*共享*这些页，
并围绕这棵树*调度*：

- **页上的基数树。** token id 以页为粒度键入基数树。整页只有在其 K/V
  算完之后才进树；运行中的请求对匹配路径加 lock 引用，驱逐不能从活
  序列脚下抽页。驱逐是对未加锁叶子的 LRU（节点仅当其整棵子树都未加锁
  才可驱逐），向上级联。插入去重：与树页相同的私有页被释放、改挂树块。
- **prompt *与*输出都留在缓存。** 请求结束时，其已算页 —— prompt 与
  生成 token 一视同仁 —— 留在树里，可驱逐但可匹配。下一轮对话（或
  另一个带相同 system prompt 的请求）匹配前缀、跳过重算；
  `meta_info.cached_tokens` 报告跳过量。`disable_radix_cache=True`
  关闭匹配，结束即释放页。
- **缓存感知准入。** `schedule_policy="lpm"`（默认）按最长缓存前缀
  排序等待队列（FCFS 打破平局），缓存热的请求插队；`"fcfs"` 保持严格
  到达序。准入先匹配前缀、检查页池装得下剩余部分，失败时 *unmatch*
  而不释放属于树的页。chunked prefill 把长 prompt 的预算摊到多个
  step；`max_running_requests` 限制批大小。
- **Retract 抢占。** decode step 分不到下一页时，调度器 retract 一个
  运行中请求：其已算整页缓存进树，请求以 `num_computed_tokens = 0`
  回到等待队列 —— 再准入通常命中自己的缓存前缀，抢占代价是一次
  重匹配，而非整段重 prefill。
- **服务并发。** 与 vLLM 子集一致，HTTP 服务器的全局锁按**每个引擎
  step**持有，而非按请求：HTTP 线程并发解析/序列化，而每次
  `engine.step()` 串行执行（torch 子集与 KUDA context 都是单线程）。
  并发请求因此通过同一个缓存感知调度器交错各自的 decode token。

## 34.3 构建与运行

```sh
# 在仓库根目录：SGLang 把纯 Python 的 sglang 包装进 site-packages；
# 缺 vLLM 时自动构建它（vLLM 又自动构建 PyTorch/kuda 并驱动 python
# 移植的 torch-ext/vllm-ext 目标）。没有 sglang-ext 目标 —— 没有
# 自己的 C 模块。
make -C porting.qemu/system ARCH=aarch64 HW=virt projs Python PyTorch vLLM SGLang
make -C porting.qemu/system ARCH=aarch64 HW=virt sd

# guest 内
python3 /data/test/sglang/run_all.py        # 39 个测试（radix 缓存 + 调度器 + 引擎）
python3 /lib/python3.12/site-packages/sglang/examples/generate.py MODEL --device kuda
python3 -m sglang.launch_server --model-path MODEL --host 0.0.0.0 --port 30000
```

`projects/Makefile` 排序 `SGLang: Python vLLM`（vLLM 已拉起 PyTorch）。
入口是**模块**，与上游启动方式完全一致：EwokOS 只 exec ELF 镜像
（没有 `/bin/sh`，不支持 shebang），所以 `python3 -m sglang.launch_server`
就是入口。从另一台机器把 OpenAI 兼容客户端指向 `http://HOST:30000/v1`，
或使用原生 `/generate` 路由。

## 34.4 验证

- **SGLang 宿主套件**：39 个 unittest 用例 —— radix 缓存（页对齐
  匹配/插入、lock 引用与驱逐、去重、LRU 顺序、级联叶驱逐、flush、
  禁用模式）、调度器（LPM 插队、FCFS 队头阻塞、chunked prefill 预算、
  运行数上限、decode 页边界、retract + 缓存命中再准入、输出页缓存）、
  引擎（对照与 vLLM 套件共享的纯 Python 参考 forward 的 greedy、
  GGUF pair-RoPE、gemma2 fixture 继承 —— post-norm + softcap 来自
  vLLM 特征表 —— 以及 radix 复用 `cached_tokens`、有/无缓存采样等价、
  stop 字符串、容量上限、种子确定性、batching 不变性、input_ids、
  flush_cache、cpu↔kuda、chat、诚实拒绝）。
- **HTTP 协议（宿主）**：`scripts/test_http.sh` 驱动真实子进程服务器 ——
  health/model_info/server_info、`/generate` 模式 + 确定性 + radix
  复用 + flush_cache + input_ids + 累积 SSE、OpenAI models/chat/
  completions 非流式 + SSE、usage 算术、400/404 处理、并发 batching
  （16 项检查）。
- **vLLM 回归**：底层 vLLM 子集的 82 用例宿主套件保持全绿（顺带修复了
  `fence.cu` / `q46k_gemv.cu` 里两个既有的 KUDA CPU-sim 守卫 bug）。
- **Guest（QEMU virt，aarch64）**：`/data/test/sglang/run_all.py`
  在进程内跑同样 39 用例 —— cpu 与 kuda 上 `Ran 39 tests ... OK`；
  fixture/oracle 来自共享的 `/data/test/vllm` 套件。服务器另经 QEMU
  user-net hostfwd 以宿主→guest 方式验证：`/health`（200）、
  `/get_model_info`、`/get_server_info`、`/generate`（greedy 确定性；
  重复调用报告 `cached_tokens=4` 的 radix 复用）、`/flush_cache`
  （`flushed_pages=3`）、`/v1/models`、`/v1/completions`、
  `/v1/chat/completions`，以及两种 SSE（累积式原生 `/generate`、
  增量 chat chunk）。
- **真机（8gen3，Adreno 690）**：把纯 Python 包与测试套件部署到已
  运行 torch/vLLM 栈的真机；`/data/test/sglang/run_all.py` 进程内跑
  同样 39 用例 —— `Ran 39 tests ... OK`（2.98s），含 cpu↔kuda 等价。
  服务器经 WLAN 以宿主→真机方式验证，17/17 项通过：
  health/model_info/server_info、greedy 确定性、radix 复用
  （`cached_tokens=4`）、flush_cache 归零、input_ids、原生累积 SSE、
  OpenAI models/completions/chat（非流式 + 增量 SSE）、usage 算术、
  400/404。板上 `_torch.so` 链接可移植 KUDA CPU 模拟运行时（设备名
  `EwokOS KUDA sim (CPU)`），故真机上的 `kuda` 与 QEMU 同为模拟后端；
  经 `TORCH_KUDA_IMAGE` 加载 BSP 算子镜像需要 BSP 链接的 KUDA 运行时
  —— 属 native `llm`/kudacc 栈的 Adreno 路径（[31](31-kudacc.zh.md)）。
  已用 device-resident 一代栈（device-only torch 存储、分块上传 GGUF
  加载器、`attn_output`/`attn_o` 名称别名）复验：重建 aarch64 CPU 模拟
  `_torch.so`/`_vllm.so` 与三个包逐文件 md5 校验部署 ——
  `Ran 39 tests ... OK`（0.961s），vLLM 客端套件 `Ran 67 tests ... OK`
  （5.5s），宿主→真机 HTTP 16/16 项通过，含页粒度 radix 复用
  （90 token 提示 `cached_tokens=80`）、超上下文提示干净返回 400、
  累积式 SSE。2026-12-26 在 vfs/vfsd/sdfsd/shell 修复后复测通过：
  `/data/test/sglang/run_all.py` 39 用例（含 cpu↔kuda 等价）全过，
  torch 子集套件同步通过（[29](29-pytorch.zh.md)）。
- **真实 GPU 真机（Strix Halo，Radeon 8060S gfx1151）**：同样 39 用例
  跑在*真实 GPU* 上 —— `TORCH_KUDA_IMAGE=/lib/kuda/ops.gfx1151`，
  BSP 链接的 `_torch.so` 其 KUDA 后端搭乘 g2dd CL 通道
  （`CL_DISPATCH_KARG`），计算与存活的 GUI 共存而非独占 GPU。
  `Ran 39 tests ... OK`，0.939s（设备名
  `AMD Radeon 8060S (gfx1151, Strix Halo)`）；torch `matmul` 正确性
  另行核对（ones(256)² = 256 精确，arange(4)² 与纯 Python 参考一致）。
  跑前跑后 `g2dd` 空闲 0% CPU，窗口系统全程持续渲染
  （[28.6](28-kuda.zh.md)）。
- **设备常驻 1B 端到端（同一块板）**：`sglang.Engine` 以 `--device cuda`
  把真实的 ~800MB GGUF（Llama-3.2-1B，`/llama.gguf`）完整装入内核的
  `sys_dma` 设备内存 —— 权重、KV cache 与 rope 表全程不进进程堆，由
  vLLM 子集的分块设备 loader 流式上传（[30.2](30-vllm.zh.md)）。模型
  加载约 28s；离线 greedy decode "Count" prompt 与原生 Linux vLLM 参照
  一致（generate 2.78s）。随后 `python3 -m sglang.launch_server
  --model-path /llama.gguf --device cuda` 经网络对外服务同一模型：
  `/health`、`/get_model_info`、`/generate` 以宿主→真机方式验证 ——
  24 token 的 `/generate` 与参照续写逐字一致，连续三次请求返回相同
  文本（设备内存回收稳定），python3 进程保持 43MB 堆 / 2MB shm，
  GUI 全程存活。

Guest 回环 HTTP *客户端*受 EwokOS TCP 栈限制，因此 guest 侧服务器验证
与 vLLM 子集一样采用宿主→guest；服务器通过跳过不支持的
`getsockname()`/`getfqdn()` 查询的 `server_bind` 重写绑定确定的
host:port。验证期间发现并修复了一个 guest 独有 bug：guest 的 vLLM
测试助手把自己的目录插到 `sys.path[0]`，在 unittest 发现阶段遮蔽了
本套件同名的 `test_*.py` 模块 —— SGLang 助手现在在加载它们之后恢复
`sys.path`。

## 34.5 这个节点为什么重要

- **第二个服务框架，零新增 C。** `from sglang import Engine` 与
  `python3 -m sglang.launch_server` 跑在同一套静态栈上，*没有*新 C
  模块、没有新扩展目标 —— SGLang 特有层整体是导入 `vllm` 的纯 Python。
  分层（KUDA → PyTorch → vLLM → SGLang）是组合而非复制。
- **前缀复用是差异化所在。** 基数树把重复的 system prompt 与多轮
  chat 从重 prefill 变成缓存命中，LPM 调度器 + retract 抢占正是围绕
  这一事实构建 —— 定义 SGLang 的思想，跑在微内核上。
- **标准 API、标准格式。** 上游形状的 `Engine` 结果、原生 `/generate`
  契约与 OpenAI 路由意味着：为上游 SGLang 编写的客户端原样对接
  EwokOS，权重仍是 vLLM 子集加载的那批 GGUF/HF/npz。

---

底层服务层见 [30 KUDA 上的 vLLM](30-vllm.zh.md)，框架见
[29 KUDA 上的 PyTorch](29-pytorch.zh.md)，计算层见
[28 KUDA](28-kuda.zh.md)；不熟悉的缩写见[术语表](99-glossary.zh.md)。