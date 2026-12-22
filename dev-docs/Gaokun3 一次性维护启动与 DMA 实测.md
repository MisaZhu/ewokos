# Gaokun3 一次性维护启动与 DMA 实测

2026-12-22，Gaokun3 经 SSH 进入一次性维护环境，完成硬件测试后重启回原桌面。测试程序、路由寄存器回读和计时见本机 [SSH 日志](../dist/gaokun3-maintenance/device.log)。这是对[上一轮独立测试](Gaokun3%20独立%20DMA%20测试与启动保护.md)的补充。

## 两种启动方式

本地[私有维护镜像](../dist/gaokun3-maintenance/gaokun3-maint-private.img)大小 606076928 字节，SHA-256 为 `9ac935705195304df6f26ce038b2786c3af4c8947a80333559f36b88f7ce44c8`。保留 v6 的 GPT、EFI 和内核，检查了 RAMFS 及持久根文件系统，回读的独占程序与本次实测版一致。镜像含原基线 SSH 主机密钥，限本机保管。该镜像未刷盘、未独立上板启动，网络清单为空。重建时在私有产物目录运行 `python3 build.py "$PWD"`，需保留 v6 基线及 base.rd、base-ram.img。

真机按用户指定通过 SSH 更新。沿用当前 USB 根文件系统，在 [init 的同步启动顺序](../system/basic/sys/init/init.c#L447) 中新增临时 `/etc/init0.rd`，由 [gk_once](../hardwares/qcom/8gen3/3rd/matebook/drivers/platform_touch/maintenance/gk_once.c) 核对启动者、配置和预装 shell。先注释入口、同步、回读、删除、再次同步，确认后运行维护服务。保持前台等待，防止普通桌面和维护服务并行启动。原启动文件未被替换。

维护启动后 SSH 可用，出现 /dev/console0，未出现 /dev/touch0、/dev/x、/dev/bt0。桌面运行时 guard-only 拒绝，维护环境放行。所有硬件阶段均手动执行。板上配置注明未引出 UART17，Mac 也未检测到外接串口。代码同时输出内核日志与刷新后的标准输出，本次证据来自 SSH，未取得物理串口记录。

## 分阶段结果

| 阶段 | 观察 |
|---|---|
| snapshot、tables | SID 0x563 无匹配，162 项中仅考虑前 128 项，119 项可候选。固定 28672 字节，TX/RX IOVA 分别为 0x40000000、0x40002000。页表检查和释放均通过 |
| 初次 FIFO | TX 和 RX 均为 5063，报告未通过校验。停止后补充并单独执行面板初始化 |
| panel-init | 生产协议启动扫描一次，前三帧全零，第 4 帧标记 5AA5、校验和 0、网格有效。独立 FIFO 复查用时 5742 µs |
| cb、s2cr | CB109 独立配置后禁用。CB108 在 SMR 无效时验证 S2CR 写入及恢复到 0x20000 |
| route | 槽 127 指向 CB107，SMR 回读 0x80000563，撤销后为 0，S2CR 恢复 0x20000 |
| dma | CB106，单帧屏蔽中断，收发各 5063 字节，4975 µs，休眠 5 次，校验通过 |
| irq | CB105，INTID 639 进入 1 次，休眠 1 次，收发各 5063 字节，4341 µs，校验通过 |

IRQ 阶段从传输调用开始到进入处理函数为 4304 µs，完成标记在 4321 µs，标记到传输返回为 20 µs。这些数据包含 SPI 线上的传输时间，不能用来计算外部 IRQ 边沿至处理函数的延迟或物理首触延迟。两次 DMA 的 FSR 均为 0x400，实际故障位为 0。撤销后确认 SID 无匹配、固定内存释放。为避免向 CBAR 回写非一级翻译类型，已使用的上下文保持禁用并跳过后续分配，候选变为 CB104。禁止在一次启动中无限循环分配。

## 启动停顿的定位边界

本次证实冷启动时单凭 SPI 返回成功无法判定面板就绪。旧路径在打开 SPI 时就尝试启用 DMA，早于面板的复位、短寄存器访问及首帧检查。此次验证的顺序为 FIFO 初始化面板、有效帧检查、路由发布、单次 DMA、独立 IRQ 测试。新维护工具在收不到有效帧时停止，普通驱动继续隔离未经验证的启动参数。旧版槽 161、旧等待方式、面板初始化短事务和并发设备的影响没有逐一复现，不能把历史启动停顿归结为其中某项。

下一步应在隔离环境验证只对完整报告使用 DMA、短事务走 FIFO，连续多帧复用同一上下文，再验证异常撤销和桌面共存。禁止把本次一次性工具配置成常驻启动服务。

## 验收与恢复

在 [platform_touch](../hardwares/qcom/8gen3/3rd/matebook/drivers/platform_touch) 目录使用匹配板上系统的库和工具链，运行 `make CCACHE= all lab lab-exclusive`、`make CCACHE= -f maintenance/Makefile once once-test` 和 `sh tests/run.sh`。普通及 ASan/UBSan 测试各有 107 行通过记录，含回放汇总。见[校验清单](../dist/gaokun3-maintenance/SHA256SUMS)。

恢复重启后确认状态栏、启动器、/dev/x 和 /dev/touch0 可用。已删除临时入口的过滤副本、/etc/gk_ssh.rd 和 /sbin/gk_once。维护文件留在 /home/misa/gkm2112，实测完整版文件名为 touch_dma_lab_p。原 init.rd、横屏配置和 xtouch 映射 MD5 分别保持为 38f814906c9791694cf12f6f19c1669f、1db26b4ee542a627aa1eb60bc687d571、b4d2eec3741b8ba9b0cf3aa06f01e31f。原 touch2 为 FIFO，约 32 秒有效帧从 1413 增至 2977，SPI 错误从 15 增至 38，仍需单独排查。
