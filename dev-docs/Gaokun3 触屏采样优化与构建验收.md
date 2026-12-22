# Gaokun3 触屏采样优化与构建验收

本轮只完成源码、驱动构建与本地测试。设备仍在运行原版。未写入设备，未更改启动、显示、方向、触摸坐标或触控板配置。

## 产物与基线

- [新版 AArch64 驱动](../dist/gaokun3-touch-p1/platform_touch) 为 228,192 字节，静态链接，无未定义符号。两次独立构建逐字节相同。[构建日志](../dist/gaokun3-touch-p1/build.log) · [SHA-256](../dist/gaokun3-touch-p1/SHA256SUMS)
- [原版](../dist/gaokun3-touch-p1/platform_touch.original) 取自之前用于真机的镜像构建目录。原版重建结果与镜像文件逐字节相同，MD5 与此前真机测得的 `f7087a869877eacfb30d238446878ce2` 一致。
- 此工作区的硬件子仓原来只有旧的 himaxd。已将真机对应的 [platform_touch](../hardwares/qcom/8gen3/3rd/matebook/drivers/platform_touch) 加入板级 Makefile，并保留原有构建项。现有真机的启动脚本已经指定 platform_touch。两个生产者不能同时占用 /dev/touch0。

## 策略

原版在不触摸的 53 秒内采集 3,303 帧，占用单核约 33%～34%，没有新增读取失败。每帧在线传输 5,063 字节，9.6 MHz 下理论线时约 4.22 ms，期间 CPU 轮询 FIFO。

新版在无触点持续 500 ms 后调整读完一帧到下一次读取的间隔。发现触摸后恢复 10 ms。滤波和跟踪持续运行，滤波最大值低于检测阈值时跳过区域搜索、手掌识别、峰值和坐标求解。最大值统计并入原有扫描。

| 模式 | 空闲间隔 | 60 秒空闲读取 | 模拟 SPI 占用时长 | 读完空帧后立即按下 | 读起始锁存后刚好错过 |
|---|---:|---:|---:|---:|---:|
| fast | 10 ms | 3,896 | 21.038 s | 15.4 ms | 20.8 ms |
| adaptive（默认） | 14 ms | 3,092 | 16.697 s | 19.4 ms | 24.8 ms |
| eco（可选） | 30 ms | 1,694 | 9.148 s | 35.4 ms | 40.8 ms |

[模型数据](../dist/gaokun3-touch-p1/cadence.csv) · [首次接触](../dist/gaokun3-touch-p1/first-contact.log)。测试使用真实求解代码和虚拟面板，假定每次 SPI 读帧固定为 5.4 ms。三种模式持续按住均为 3,896 帧/60 秒，约 64.9 Hz。模型没有计入物理扫描、抢占、解算耗时和显示延迟。省电模式可能漏掉短按。未证实首触 ≤20 ms、空闲单核 ≤2% 或滑动 ≤10%。

GPIO175 是帧边界脉冲，未证实可作为仅在有触点时触发的唤醒源。现有板级 DMA 接口仅支持接收，Himax 需要单次片选内的命令发送和接收。未启用未经验证的 DMA 或中断路由。保留 FIFO 时序，跳过无待清除位时的寄存器写入，移除正常读帧的周期日志。

## 回归与诊断

[主机回归和 ASan/UBSan 结果](../dist/gaokun3-touch-p1/tests.log) 覆盖多点、抬起、槽位复用、溢出、取消、短按、损坏帧、SPI 超时和恢复。持续 20 轮损坏帧的尝试次数由 140 次降到 55 次。SPI 硬故障会取消当前手势，按 50、100、200、400、800、1,000 ms 退避并重新打开总线，正常采样后复位。

在驱动目录执行 `sh tests/run.sh` 和 `sh tests/cadence.sh`。交叉构建需要配套的 8gen3 用户态头文件、库和 AArch64 工具链，执行 `make CCACHE= -j4`。

新版运行后可使用以下命令。模式只影响当前运行实例。建议用相同场景比较各模式的 CPU、有效帧率、第一次按下和连续滑动，并检查短按与取消。对两次 status 做差，spi_us 和 solve_us 是累计墙钟微秒，包含等待和抢占，不能直接作为 CPU 时间。

```sh
devcmd /dev/touch0 status
devcmd /dev/touch0 mode fast
devcmd /dev/touch0 mode eco
devcmd /dev/touch0 mode adaptive
```
