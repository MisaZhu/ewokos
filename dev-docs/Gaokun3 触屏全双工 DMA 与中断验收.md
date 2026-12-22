# Gaokun3 触屏全双工 DMA 与中断验收

目标是空闲时驱动占用单核低于 2%，从物理接触到首个按下事件小于等于 20 ms。

## 2026-12-22 真机复验

已获准重启。新驱动保存在 `/drivers/matebook/touch2`，原驱动保留。仅更改 `/etc/init.rd` 第 52 行，启动参数为 `/dev/touch0 --dma-identity`。启动文件备份在 `/etc/init.rd.before-touch2`。驱动和启动文件均已逐字节回读核对。横屏和触摸坐标配置未改动。

**DMA 未激活。** 重启后 `dma_requested=1 dma_setup=-7 dma_active=0`。只读检查 APPS SMMU 的 162 个路由项，QUP0 SID 0x563 没有匹配，sCR0 为 0x00210406，USFCFG 为 1，未匹配流会报错。驱动在提交 DMA 前回退到 FIFO。下一步需要为该流建立受限的 DMA 缓冲区映射并使用对应 IOVA，保留全局安全策略。

重启前原版两次 ps 采样为 32% 和 34%。重启后 20:25:48 至 20:26:51 空闲窗口内，5 次 ps 均为单核 27%，未达标。有效帧从 2355 增至 5579，触控读取计数保持 332。累计 SPI 错误为 14，窗口内无新增。该结果为 FIFO 采样，不能用于评估 DMA 性能。尚无外部同步接触时间戳，首触延迟未测。见 [真机日志](../dist/gaokun3-touch-p2/device.log) 和 [只读探针](../dist/gaokun3-touch-p2/smmu_probe.c)。

## 传输与保护

- [平台接入](../hardwares/qcom/8gen3/3rd/matebook/drivers/platform_touch/q8b_platform.c) 使用 QUP0 SE6 的传输中断。按 [SC8280XP 设备树](https://github.com/torvalds/linux/blob/master/arch/arm64/boot/dts/qcom/sc8280xp.dtsi)，SPI 控制器在 0x998000，GIC SPI 607 对应 EwokOS 原始中断号 639，QUP0 的 SMMU 流 ID 为 0x563。GPIO175 在空闲时也会出现帧脉冲，驱动仍按时采样，不能靠它判定手指按下。
- 启动时只读检查 APPS SMMU 的流匹配表和默认策略，仅接受可判断为直通的路由。检查依据见 [ARM SMMU 寄存器定义](https://github.com/torvalds/linux/blob/master/drivers/iommu/arm/arm-smmu/arm-smmu.h)。不修改全局映射，也不支持需单独分配 IOVA 的翻译域。检查仅反映启动瞬间的状态，运行期间其他服务不得重配该流。
- [全双工引擎](../hardwares/qcom/8gen3/3rd/matebook/drivers/platform_touch/q8b_dma.c) 复用一块 12 KiB 连续非缓存内存，分成收发两区，支持协议层原地收发。先准备 RX 再准备 TX，单次命令同步收发。参考 [GENI DMA 描述符设置](https://github.com/torvalds/linux/blob/master/drivers/soc/qcom/qcom-geni-se.c) 和 [SPI 完成处理](https://github.com/torvalds/linux/blob/master/drivers/spi/spi-geni-qcom.c)。
- 发送后用带令牌的超时阻塞替代逐字轮询。中断累计双向完成状态，主循环确认引擎空闲、长度正确后才复制数据。等待预算为理论线时加 8 ms。超时、总线故障和短传输会屏蔽中断，发出中止及复位请求，隔离缓冲区，禁止在途重放或自动重新打开。此时触屏会停止服务，应保留诊断并在确认安全后重启恢复。

## 性能预算

[原版真机基线](Gaokun3%20触屏采样优化与构建验收.md) 空闲时约占单核 33%～34%。[模拟时序](../dist/gaokun3-touch-p2/cadence.csv) 使用相同的 5.4 ms 传输耗时，保留空帧求解跳过。表中为两种触摸时相，未包含面板内部扫描、调度抖动和上层派发。

| 路径 | 空闲间隔 | 空帧读完后按下 | 刚错过读起始锁存 |
|---|---:|---:|---:|
| P1 adaptive | 14 ms | 19.4 ms | 24.8 ms |
| DMA adaptive | 10 ms | 15.4 ms | 20.8 ms |

在成功读取且没有后续寄存器访问的 DMA 帧中，求解和发布占用的时间计入静默期。单独注入 750 µs 发布耗时后，剩余等待为 9.25 ms。执行诊断寄存器快照后仍完整等待 10 ms。

5,063 字节在 9.6 MHz 下理论线时约 4.22 ms。最不利锁存时相下，两次传输加 10 ms 间隔的理论值约 18.44 ms，留给额外开销约 1.56 ms。模拟仍有 20.8 ms 的超标情形。按每秒约 65～70 帧计算，2% 单核预算约为每帧 285～308 µs CPU 时间。CSV 的 spi_busy_us 是模拟总线占用时间，不能换算为驱动 CPU 时间。

## 本地复验与后续上板

两次独立构建得到相同的 [AArch64 静态驱动](../dist/gaokun3-touch-p2/platform_touch)，232,840 字节，无未定义符号。普通构建和 ASan、UBSan 构建均通过 3 组原有回归、22 个 DMA 场景及采样节奏测试。覆盖原地收发、单向调用、乱序完成、超时后迟到中断、短传输、分配失败和 SMMU 拒绝等情况。

在驱动目录运行 `sh tests/run.sh` 和 `sh tests/cadence.sh`。查看 [回归日志](../dist/gaokun3-touch-p2/tests.log)、[构建日志](../dist/gaokun3-touch-p2/build.log) 和 [产物校验](../dist/gaokun3-touch-p2/SHA256SUMS)。模拟寄存器只能验证软件行为，未覆盖实物布线、固件模式、真实 IRQ 投递和 DMA 总线访问。

1. 原启动方式仍走 FIFO，保留轮询。仅在后续获准的独占启动测试中使用 `platform_touch /dev/touch0 --dma-identity`，不能与旧实例并行运行。
2. 间隔读取 `devcmd /dev/touch0 status`。应有 dma_requested=1、dma_setup=0、dma_active=1，dma_irqs 和 dma_completed 持续增长，dma_faulted、dma_errors、dma_timeouts 为零。检查有效帧、校验错误和丢帧。初始化失败时 -1 表示状态异常，-2 分配失败，-3 地址异常，-4 注册失败，-5 引擎不可用，-6 注销失败并隔离，-7 无法确认 SMMU 直通。回退 FIFO 的样本不计入 DMA 成绩。
3. 桌面静置后测三轮各 60 秒，记录进程 CPU 时间增量除以墙钟时间，按单核口径报告。另测连续拖动、多指、短按和抬手，核对无粘连及虚假点击。
4. 用同步外部接触触发和事件时间戳测至少 100 次空闲首触，覆盖不同帧相位，报告 P50、P95、最大值和漏触数。单帧 SPI 耗时不能代表首触延迟。若用高速录像测到屏幕反馈，单列为端到端显示延迟。
