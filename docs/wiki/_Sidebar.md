**EwokOS OS Tutorial / EwokOS 操作系统教学**

**[English Home](Home) · [中文首页](Home.zh)**

Part 1: Getting Started / 第 1 部分：起步
* 01. [Introduction](01-intro) · [认识操作系统](01-intro.zh)
* 02. [Setup](02-setup) · [开发环境搭建](02-setup.zh)
* 03. [First Bare-Metal Program](03-baremetal) · [第一个裸机程序](03-baremetal.zh)

Part 2: The Kernel / 第 2 部分：内核
* 04. [Privilege & Exceptions](04-exception) · [CPU 特权级与异常](04-exception.zh)
* 05. [Memory & MMU](05-mmu) · [内存管理与 MMU](05-mmu.zh)
* 23. [Cache Maintenance](23-cache) · [缓存维护](23-cache.zh)
* 06. [Interrupts & Timers](06-interrupt) · [中断与定时器](06-interrupt.zh)
* 07. [Processes & Scheduler](07-process) · [进程与调度器](07-process.zh)
* 08. [System Calls](08-syscall) · [系统调用](08-syscall.zh)
* 09. [IPC](09-ipc) · [IPC 进程间通信](09-ipc.zh)
* 21. [Capability](21-capability) · [Capability 权限机制](21-capability.zh)
* 33. [RCU-lite & the Big Kernel Lock](33-rcu) · [RCU-lite 与大内核锁](33-rcu.zh)

Part 3: Userland / 第 3 部分：用户态
* 10. [Filesystem & Storage](10-filesystem) · [文件系统与存储](10-filesystem.zh)
* 11. [Boot: init & shell](11-init) · [启动流程 init 与 shell](11-init.zh)
* 12. [Writing Apps](12-apps) · [编写自己的应用](12-apps.zh)

Part 4: The Full System / 第 4 部分：完整系统
* 13. [Graphics & Windows](13-graphics) · [图形系统与窗口系统](13-graphics.zh)
* 20. [xwm Window Manager](20-xwm) · [xwm 窗口管理器](20-xwm.zh)
* 22. [xserverd Compositor](22-xserverd-render) · [xserverd 合成器与脏区机制](22-xserverd-render.zh)
* 35. [VNC & Headless Operation](35-vnc) · [VNC 远程显示与无头运行](35-vnc.zh)
* 36. [Trace: tracefs, Scheduling Events & User Markers](36-trace) · [Trace：tracefs、内核调度事件与用户埋点](36-trace.zh)
* 14. [Image & Flashing](14-raspi-image) · [制作镜像并烧录](14-raspi-image.zh)
* 15. [Debugging & Beyond](15-debug) · [调试与进阶](15-debug.zh)

Part 5: The ewokos Series (Libraries) / 第 5 部分：ewokos 系列（库生态）
* 16. [Library Overview](16-libs-overview) · [库生态总览](16-libs-overview.zh)
* 17. [The libc](17-libc) · [EwokOS 的 libc](17-libc.zh)
* 18. [Common Libraries](18-libs) · [EwokOS 常用库](18-libs.zh)
* 19. [Extra Libraries](19-extra-libs) · [EwokOS 扩展库](19-extra-libs.zh)
* 25. [Runtime Dynamic Loading (dlopen)](25-dlopen) · [运行时动态加载 dlopen](25-dlopen.zh)

Part 6: GPU & Compute / 第 6 部分：GPU 与计算
* 27. [GPU Support Across Platforms](27-gpu) · [主流平台的 GPU 支持](27-gpu.zh)
* 28. [KUDA: CUDA-Compatible Compute](28-kuda) · [KUDA：CUDA 兼容计算层](28-kuda.zh)
* 29. [PyTorch on KUDA](29-pytorch) · [KUDA 上的 PyTorch](29-pytorch.zh)
* 30. [vLLM on KUDA](30-vllm) · [KUDA 上的 vLLM](30-vllm.zh)
* 34. [SGLang on the vLLM Subset](34-sglang) · [vLLM 子集上的 SGLang](34-sglang.zh)
* 31. [kudacc: In-House CUDA Compiler](31-kudacc) · [kudacc：全自研 CUDA 编译器](31-kudacc.zh)
* 32. [KUDA Graphs: Launch Orchestration](32-kuda-graph) · [KUDA Graph：CUDA 兼容的发射编排](32-kuda-graph.zh)
* [Live cover (screenshots + platform map)](https://misazhu.github.io/ewokos/webpages/) · [在线封面（截图 + 平台全景）](https://misazhu.github.io/ewokos/webpages/)

Appendix / 附录
* 99. [Glossary](99-glossary) · [术语表·专业名词速查](99-glossary.zh)
* [Q8B Step by Step](https://github.com/MisaZhu/ewokos/blob/master/docs/benchmark/q8b-kuda-step-by-step.md) · [Q8B 手把手：构建、SD 卡与启动测试](https://github.com/MisaZhu/ewokos/blob/master/docs/benchmark/q8b-kuda-step-by-step.zh.md)
