# P10 显示待机与长期试运行

原生桌面的控制中心新增 Sleep。使用 evdev 时也可按 Ctrl+Alt+S，同一会话用户可运行 `ewwayd sleep`、`ewwayd wake`，命令成功只表示接收请求。单击、触屏按下、触控板接触或按键唤醒，唤醒事件由桌面消费。待机不会替代锁屏认证。

待机时取消拖动和输入捕获，保留窗口与会话连接，逐输出同步提交全黑帧，暂停合成和帧完成回调。异常输出在约两秒重试预算后触发恢复，阻塞式驱动调用的耗时另计。唤醒后恢复焦点，强制所有输出全刷。串口记录 WL_STANDBY、WL_STANDBY_FAILED、WL_RESUMED。当前范围为显示待机，未关闭背光、挂起 SoC 或接管物理电源键，实际休眠恢复仍需硬件验证。

在具备 virt SDK、kernel8.img 和包含 daily 的独立 Wayland 根目录后运行：

```sh
python3 -B porting.qemu/test_wayland_p10.py --hvf --cycles 4 --output /tmp/p10-short
python3 -B porting.qemu/test_wayland_p10.py --hvf --hours 24 --output /tmp/p10-soak
```

每轮启动便笺和日历，切换至便笺并输入，交替用快捷键和控制中心待机，检查全屏黑帧、唤醒后便笺像素一致。随后切到日历强制断开，正常关闭便笺并检查资源归零。诊断快捷键仅链接在临时盘。cycles.jsonl 记录各轮耗时、恢复提交时间、合成器堆和共享内存字节数、相对首轮增长以及失败信息。默认增长超 16 MiB 失败，可通过 --max-growth-mib 修改。保留串口日志，失败且虚拟机仍响应时另存截图。

开发分支 AArch64 QEMU HVF 短测 4 轮通过，恢复提交分别为 1、4、10、2 ms，堆 23,904,256 字节和共享内存 29,523,968 字节均未增长。该时间从处理唤醒到所有同步提交成功，未计入轮询等待和物理面板扫描。未完成 24 小时和真机验收。
