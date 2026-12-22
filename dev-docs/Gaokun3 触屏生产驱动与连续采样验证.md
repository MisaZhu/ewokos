# Gaokun3 触屏生产驱动与连续采样验证

## 生产路径

[platform_touch](../hardwares/qcom/8gen3/3rd/matebook/drivers/platform_touch) 保留默认 FIFO 和原有 identity 检查。复现整机失去响应后，当前代码隔离了 `--dma-smmu`、`--dma-report` 和 `--dma-report-test`。后两个参数保持 FIFO，状态显示 `dma_blocked=production-quarantine`。仅独立维护环境的 `--dma-report-manual` 可由 root 请求测试。每次建立映射前检查显式维护标记、设备归属、桌面和蓝牙占用。确认上报选择寄存器、正常采样的有效 FIFO 帧后，驱动在下一次读完整报告前建立映射。上报选择检查和初始化短事务均在 FIFO 完成。

只有读事件栈的完整 5063 字节全双工命令使用 DMA。驱动复用同一份页表和固定缓冲区，报告前后检查路由所有权及故障位。寄存器事务在静止状态屏蔽中断并切回 FIFO。IRQ 639 处理完成后唤醒等待者。超时后仅在两通道完成、长度准确、总线空闲且路由仍有效时接收数据。状态无法确认时隔离在途资源，禁止盲目重开。

手动模式允许一次有上限的传输，回到 FIFO 并验证有效帧后才能开始连续模式。测试模式的 recover 仅能请求一次，检查实际撤销、有效 FIFO、重新映射和有效 DMA 帧，成功为 recovery=4。它不向总线注入错误。手动模式的 stop-dma 在采样边界执行安全退出。

## 测量口径

用 [touchcpu](../hardwares/qcom/8gen3/3rd/matebook/drivers/platform_touch/perf) 汇总该进程及线程的内核运行时间采样值。CPU 以一个逻辑核为 100%。测试前后核对接触、队列和错误计数。first_scan_us 从有触报告的采样开始计至事件发布，first_span_us 从前一个空报告采样开始计至发布。两者均不含屏幕合成，无法确定物理接触时刻。统计桶依次为小于 15 ms、15 至不足 18 ms、18 至 20 ms、超过 20 ms。

## 上板记录

2026-12-22 在原桌面上，touch2 使用 FIFO，60.171 秒共 161 个样本，均值 28.04%，峰值 39.00%。第一版 touch4 在启动期间启用 DMA，试启动停在启动画面，网络响应但 SSH 端口拒绝连接。用户手动重启后恢复 touch2。该次缺少中断和总线现场，无法断言停顿的具体原因。

修正版 touch5 使用一次性入口，在网络服务后提前启动 SSH，触屏先保持 FIFO。原 init.rd、横屏及触屏映射保留。AArch64 干净重建与上传文件一致，普通与 ASan/UBSan 两轮各 124 条通过记录（含回放汇总），覆盖 256 个连续 DMA 报告、128 个穿插短事务、迟到中断、风暴、路由异常及安全回退。

本机保存了 [SSH 采样记录](../dist/gaokun3-touch-production/device.log)、[主机测试](../dist/gaokun3-touch-production/manual.log)、[ASan/UBSan 测试](../dist/gaokun3-touch-production/manual-san.log) 和[一次性入口测试](../dist/gaokun3-touch-production/trial2.log)。

## touch5 真机复现

22:03 SSH 确认进程 142 为 touch5，桌面状态栏和启动器运行，一次性入口已删除。FIFO 出现传输失败后从第 6 次打开恢复到第 7 次打开，有效帧从 2720 增至 3147。驱动记下 3 次按下、3 次抬起、38 个接触帧，无丢弃和取消。3 次 first_scan 均小于 15 ms，3 次 first_span 均超过 20 ms，最大 27.101 ms。这些样本全部来自 FIFO。

22:03:48 发出 32 帧有限请求，返回 phase=1、limit=32、session_reports=0、dma_active=0。该结果仅证明请求进入队列。此后状态查询返回 cmd_fail，已有 SSH 会话无法完成 ps，新 SSH 连接在协议横幅交换阶段超时，现场确认整个桌面无响应。未执行连续模式或 recover。没有证据表明卡在第几帧，也不能确定是否已发布路由、收到中断或开始撤销。禁止将这一版作为正常桌面默认驱动。

## 恢复与下一轮定位

手动重启后 SSH 核实 PID 132 为原始 touch2，启动脚本、原驱动、横屏和触屏映射的校验均与备份一致。状态栏、启动器和触屏均在运行，22:06:40 至 22:08:12 有效帧从 2114 增至 6596，累计 SPI 错误保持 8。已清除两轮试启动入口、临时系统文件和用户目录内两版驱动，gkt2128 仅保留 touchcpu。保护版仅在本地构建，[常规测试](../dist/gaokun3-touch-production/guard.log)和[消毒器测试](../dist/gaokun3-touch-production/guard-san.log)各有 126 条通过记录，含回放汇总。

独立维护实验成功的单次 IRQ 用 CB105，桌面只读快照曾选出 CB109，故障时实际分配未知。另一个风险是 [IPC 调用方等待中断](../kernel/kernel/src/ipc.c#L1576) 时，[中断结束](../kernel/kernel/src/interrupt.c#L389) 仅唤醒一个等待者。多个客户端在最后一次 IRQ 上排队时可能遗留等待者。该风险尚无法解释全局失去响应。下一轮应使用无桌面、无蓝牙的独立维护环境，保持同一上下文，依次检查路由、仅注册中断、屏蔽中断的单次及连续传输、独立非 IPC 进程的中断传输。阶段日志应独立于触屏 IPC。
