# P24 控制中心、通知和临时提示

## 操作

按 Alt + C、点击顶栏中央时钟或右侧状态区可打开控制中心。按 Alt + N 或点击通知入口查看历史。面板内用 Tab、Shift + Tab 或上下键切换，Enter 执行。Esc、右上角关闭或点击外部关闭面板，点内容留白保留面板。

控制中心显示网络地址和可用电量，地址仅代表已分配地址。主题按钮在明暗外观间切换，输入按钮切换 ABC 和拼音。启用 P17 时可直接选择混合、桌面或平板布局。底部提供设置、显示待机和锁屏。没有锁屏条件时锁屏不可选。小屏将通知移至标题栏，省略地址信息。

音量和亮度使用驱动读数。没有驱动的项目显示“不可用”，不参与键盘选择。可读但不可写时只显示读数。只可写的背光可请求 50%，不把该请求显示成真实亮度。原有异步服务负责下发和确认调节结果。

通知按最近优先显示，单页至多五条，支持前后翻页、返回和清空。应用启动时的取消、失败后的重试操作与合成器使用同一命中带。临时提示与历史通知互相独立。

## 验收

在合并 P24 启动器和面板后的工作树中执行。

```sh
node system/xwin/apps/nsh/tests/p15-resident.js
python3 -B porting.qemu/test_wayland_p24_panels.py --hvf --output /private/tmp/ew-p24-panels
python3 -B porting.qemu/test_wayland_p23.py --hvf --output /private/tmp/ew-p24-desktop
python3 -B porting.qemu/test_wayland_p15.py --hvf --output /private/tmp/ew-p24-legacy
```

主机矩阵覆盖中英文、触控尺寸、模式、能力缺失、只写亮度、通知翻页、选中项和 OSD 命中。QEMU 专测使用独立 2560×1440 / 200% 客户机，从控制中心进入输入法、各模式和设置，通过一次真实截图生成通知，再检查清空与返回。没有驱动的虚拟机不能验证真实亮度和音量变化。
