# Gaokun3 独立 DMA 测试与启动保护

2026-12-22 通过 SSH 检查 Gaokun3。维持当前启动盘、桌面和 touch2。用户目录 `/home/misa/tlab2056` 下的 `touch_dma_lab2`、`touch_replay2` 是本次最终在线程序，下载回读与构建产物逐字节相同。无后缀版本为初始诊断程序。未上传独占版，未替换驱动，未重启。

## 定位结果

1. [原上板记录](Gaokun3%20触屏%20SMMU%20上板记录.md) 只证实 CB107 能独立初始化和撤销。上次启动停顿没有串口断点，无法确定是否执行到了 SMR 写入。旧算法可选到槽 161。[Linux Qualcomm SMMU 驱动](https://github.com/torvalds/linux/blob/master/drivers/iommu/arm/arm-smmu/arm-smmu-qcom.c#L472-L511) 记录了部分固件的路由表范围和 FAULT 写入问题。本机是否受影响仍待验证。新代码扫描所有 162 项检查冲突，只允许从前 128 项选取候选，禁止用 BYPASS 绕过故障。
2. [内核调度](../kernel/kernel/src/proc.c#L1294) 的跨核分支用通用唤醒请求调度目标线程。[等待令牌检查](../kernel/kernel/src/proc.c#L3568) 会过滤掉发给指定令牌等待者的通用唤醒。此次用进程内软件中断复现了处理函数迟迟不能进入的问题。驱动源码与测试程序改用通用限时阻塞，保留中断完成令牌和原子完成检查，重复唤醒不延长截止时间。未修改内核。
3. 新编译的 platform_touch 遇到 `--dma-smmu` 会打印告警并走 FIFO，保留原来的 `--dma-identity` 检查。启动保护只针对新构建。真机继续由原有 touch2 提供服务。不能据此判定旧版卡启动的根因已经消除。

## 在线实测

|检查项|结果|验证边界|
|---|---|---|
|snapshot|SID 0x563 匹配 0 项，未匹配会触发 fault。前 128 项中 119 项可候选，选出槽 127、CB109。复查一致|未发布路由，候选没有被占用或保留|
|tables|固定 28672 字节，自检 TX 0x40000000、RX 0x40002000，释放成功|页表内容自检，未由 SMMU 实际翻译|
|se|SE6 固件 0x102，DMA 接口存在，模式为 0|只读寄存器，未读 FIFO 或确认中断|
|soft-scoped|核 1 到核 0，发送至进入处理函数 94127 µs，恢复另需 3 µs|单次带令牌的等待，初版另有一次约 100 ms 超时|
|soft10|核 2 到核 1，10/10 进入处理函数，发送至进入 6–74 µs，恢复 25–81 µs，合计 31–155 µs，中位数 59 µs|两组测试使用不同的 CPU 核，小样本软件中断不能换算成硬件 IRQ 或首触延迟|
|touch_replay2|ARM64 上 12 项回放通过，含双向完成、乱序、单边完成、短包、超时和总线错误|内存寄存器与注入事件，不访问 SPI|

启动文件 MD5 前后均为 `38f814906c9791694cf12f6f19c1669f`。状态栏和启动器 PID 保持 240 和 247。有效帧从 9304 增至 35146，读取记录从 1274 增至 2546。SPI 累计错误从 15 增至 54，取消计数从 2 增至 24。既往恢复期间也出现过同类故障，当前样本无法归因。最后 31 秒连续三次采样均为 ready=1、frame-ok，未新增 SPI 错误。未做物理触点与桌面动作的同步测量。

## 构建与验收

使用匹配真机的 Gaokun3 系统头文件、库和 AArch64 交叉工具链，进入 [platform_touch](../hardwares/qcom/8gen3/3rd/matebook/drivers/platform_touch) 目录，在隔离构建树执行以下命令。普通 all 目标只构建驱动。独占版仅保留在本地实验目录。

```sh
make CCACHE= -j4 all lab lab-exclusive
make CCACHE= TARGET=../../build/drivers/matebook/touch_replay SRCS=tests/dma_replay.c
sh tests/run.sh
sh tests/cadence.sh
```

普通与 ASan/UBSan 两轮各有 89 行通过记录，含回放汇总。两轮节拍模拟输出一致。四个静态 ELF 干净重建逐字节一致，无未解析符号。见 [SSH 记录](../dist/gaokun3-touch-lab/device.log)、[普通测试](../dist/gaokun3-touch-lab/normal.log)、[消毒器测试](../dist/gaokun3-touch-lab/sanitized.log) 和 [校验清单](../dist/gaokun3-touch-lab/SHA256SUMS)。

## 仍需隔离验证

当前 touch2 独占 SE6，不能在线暂停和交还控制器。QUP0 的流路由也可能涉及同一 wrapper 上的其他设备。必须先确认所有共享该 SID 的设备静止，使用独立维护环境和外部串口记录，保持现有系统盘不变。独占程序检查用户、设备节点和进程快照，无法替代硬件锁或防止其他服务随后启动。

独占版每次仅执行一个阶段，要求显式 `--exclusive`。依次检查 cb 独立上下文、s2cr 未发布路由、route 发布并回读撤销、dma 屏蔽中断单次全双工、irq 绑定 INTID 639 单次全双工。每阶段核对最后检查点、故障位和撤销结果，异常时停止。后两项要求收发各 5063 字节、报告标记和校验正确，irq 还要求实际进入硬件中断处理函数。若无法确认引擎空闲，禁止复用在途内存或继续下一阶段。当前未在真机运行上述五项。
