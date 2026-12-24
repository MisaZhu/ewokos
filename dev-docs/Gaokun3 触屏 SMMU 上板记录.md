# Gaokun3 触屏 SMMU 上板记录

**touch3 尚未通过启动验证。请保留 touch2 启动项。** 新驱动源码和诊断产物供继续排查，当前不应将 `--dma-smmu` 加入镜像默认启动流程。

## 已验证的部分

1. 真机 SE6 返回 DMA_IF=1。EwokOS 的 IPC DMA 分配、固定、获取设备持有、解除持有及释放均成功。CPU 页面 16 KiB，SMMU 采用 4 KiB 翻译粒度。
2. [映射实现](../hardwares/qcom/8gen3/3rd/matebook/drivers/platform_touch/q8b_smmu.c) 使用独立一级翻译上下文。仅映射四个数据页，TX 起始 IOVA 为 0x40000000，RX 为 0x40002000，发送区只读，接收区读写，均禁止执行。页表对设备不可见。上下文与流匹配项的查找依赖串行初始化，不支持并发分配。
3. [SPI 传输](../hardwares/qcom/8gen3/3rd/matebook/drivers/platform_touch/q8b_dma.c) 按 [Linux GENI SPI 时序](https://github.com/torvalds/linux/blob/master/drivers/spi/spi-geni-qcom.c#L833-L842) 先发起命令，再依次准备 RX 和 TX。故障时记录挂起中断、收发长度和硬件状态。
4. 两轮独立交叉构建一致。55 项本地测试在普通和 ASan、UBSan 下均通过，另有采样时序测试。[回归日志](../dist/gaokun3-touch-p3/tests.log) 和 [设备日志](../dist/gaokun3-touch-p3/device.log) 分开记录。

## 两次上板

- 首版驱动在第 7 核占用 100%，未发布 SMMU 路由，SPI DMA 未启动。电源服务未应答。恢复启动文件后，通过与 powerd 相同的同步及 PSCI 重启接口回到 touch2，确认触屏读取恢复。
- 隔离测试发现 CB108 在启用时返回 FSR=0x400。根据 [ARM SMMU 寄存器定义](https://github.com/torvalds/linux/blob/master/drivers/iommu/arm/arm-smmu/arm-smmu.h#L183-L206)，位 10 和 9 表示格式。修正后只按故障位判断，回滚时保持未使用的上下文禁用，避免恢复非一级翻译的 CBAR。CB107 在真机通过了上下文初始化和回滚，未写 SMR、S2CR，未发起 DMA。
- 修正版 MD5 为 `01ab5794a3fa0644b2167b09dd4912e2`。回读驱动与启动文件均一致，重启后卡在启动画面，SSH 不可达。没有可归因的硬件收发计数，尚无法确定停在路由发布、SPI 传输、中断处理还是其他启动步骤。空闲 CPU 低于 2% 和首触不超过 20 ms 均未验证。

## U 盘恢复

用户将 U 盘接回 Mac 后，已核对分区标识及原文件内容，备份 512 MiB 根分区。仅恢复 `/etc/init.rd` 的数据块 95092、95093 和第 49 块中 inode 476 的文件长度。重新读取 536,870,912 字节，与恢复镜像逐字节一致。[回读记录](../dist/gaokun3-touch-p3/restore.log) 和 [恢复的启动文件](../dist/gaokun3-touch-p3/init.restored) 已保存。原分区已有 inode 871（`/home/misa/gkcheck/xs4`）大小异常和块位图差异，未做其他修复。保留 touch3 文件但不启动。

用户插回启动盘后已通过 SSH 确认 `init.rd` 和 touch2 校验值与备份一致，桌面状态栏、启动器和设置应用在运行。20:53:23 至 20:53:51，valid 从 2478 增至 3993，records_read 从 594 增至 1274，SPI 错误从 4 增至 13，期间出现 ready=0，最后恢复为 ready=1、frame-ok。仍为 FIFO 模式，dma_active=0。

## 继续验证的条件

优先保留可启动系统及独立的恢复通道。下次使用可观测的分阶段测试，先保证维护终端可用，再隔离检查流路由的安装与撤销，单次短传输、单次完整报告、连续报告分别记录中断及故障状态。任何时候只允许一个触屏所有者。需要在设备重置或确认硬件停止后才能释放在途缓冲区。驱动的 first_scan_us 与 first_span_us 只表示软件时间窗口，物理触摸延迟需同步接触信号。
