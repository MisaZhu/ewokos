# xprocs 活动监视器

在 AArch64 的 EwokOS X 桌面上，按 [Native Shell 构建说明](../nsh/README.md) 启用 `NSH=yes`，再点击 Applications 左上角的绿色波形图标「xprocs」，或执行 `/apps/xprocs/xprocs`。也可以在 Applications 中搜索「进程」「活动监视器」或 `Processes`。经典界面保留在 `/apps/xprocs/xprocs-classic`。未启用 NSH 时，默认入口仍运行经典界面。

## 找到负载峰值

1. 观察 CPU 曲线。纵轴随当前窗口中的最高负载调整，上限显示在图表下方。
2. 点击峰值，锁定该次采样。进程列表、核心负载和物理内存一起回到该时刻。点击其他位置切换样本，点「实时」恢复采样。
3. 选择 CPU 核心，按 CPU 或内存列排序，点击进程查看状态、父 PID、用户和启动命令。再次点击同一行或详情区域可关闭。搜索会匹配名称、启动命令、PID 和用户名。

在表格内滚动鼠标滚轮可前后翻页。也可以点击表格下方的翻页按钮。

「暂停」只停止本应用采样，不会暂停系统进程。采样间隔约一秒，横轴按采样顺序排列。暂停和回看期间没有新增样本。历史只保存在进程内，最多 60 份完整快照，总计约 4096 条记录，至少保留最新一份。

整机 CPU 是各核忙碌时间的平均值，含内核时间。进程 CPU 汇总所属线程，以一颗核心为 100%，可超过 100%。线程数不含主进程自身。进程内存是内核上报的堆大小，和整机物理内存的统计范围不同。

## 构建与验收

主窗口通过 `renderer="nsh-xwin"` 启用 [Widget++ 渲染后端](../nsh/README.md#using-widget-with-nsh-xwin)。搜索框使用 EditLine，进程行和列标题使用 Button，CPU 历史曲线使用 Canvas。

`res/App.tsx` 由 NSH 的 QuickJS 直接加载。只读快照接口由 `../nsh/process.c` 提供，仅当入口是 `/apps/xprocs/res/App.tsx` 时注册。部署时需同时更新 `/apps/nsh` 和 `/apps/xprocs`。要显示新版入口，请一并更新 `/apps/xapps/xapps`，关闭并重新打开 Applications。TSX 文件可独立修改，下次启动生效。

完成 virt 的 NSH 构建后，从仓库根目录运行以下命令。macOS 上可加 `--hvf`。

```sh
python3 porting.qemu/test_xprocs_nsh.py --output /tmp/xprocs-test
```

加上 `--layout` 可单独运行不带观察器的最大化、还原和拖拽缩放测试。
