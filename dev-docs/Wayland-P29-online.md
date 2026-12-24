# P29 网络与浏览器

按 Alt+Space 输入 `network` 或 `browser`，回车打开。两个应用使用 NSH 和共享的 @ewok/ui 组件，跟随系统明暗主题和中英文设置。窗口缩窄时保留地址栏、主要操作和可滚动内容区。

## 网络

顶部独立显示无线网卡状态和网络服务返回的非回环 IP。QEMU 只有虚拟以太网时可以看到 IP 和无线网卡不可用提示。点重新扫描或按 Ctrl+R 请求扫描，每 2.5 秒刷新一次状态。可用网络按信号强度排列，显示安全类型和 dBm。

选择网络后输入密码并按回车或点连接。当前驱动只支持 8～63 字节密码，名称和密码均不能含空白分隔符。密码框禁止复制，提交后、取消选择或网络消失时清空。定时刷新不传密码。只在驱动确认连接至目标网络后提示成功，15 秒后仍未确认会提示检查网卡和密码。

## 浏览器

默认打开内置主页，不产生外部请求。点入门链接查看指南。Ctrl+L 选中地址，输入本地 HTML 绝对路径或明文 HTTP 地址后按回车。Ctrl+R 刷新，Ctrl+[ 和 Ctrl+] 后退和前进，两侧各保留最近八项会话记录。点击文内链接可继续阅读。底部按钮按每页八行翻页。加载失败时可重试或编辑地址。

这是文字阅读器。沿用原有 HTML 解析和 HTTP 服务，页面上限 256 KiB、512 行。不支持 HTTPS、网页脚本和完整网页布局。地址栏拒绝带用户凭据的 HTTP 地址。请勿通过明文 HTTP 传递敏感信息。

## 验收

从仓库根目录执行以下命令。QEMU 需要已构建的独立 Wayland 内核及根文件系统。

```sh
node system/xwin/apps/nsh/tests/p29-online.js
node system/xwin/apps/nsh/tests/p14-resize.js network
node system/xwin/apps/nsh/tests/p14-resize.js browser
python3 porting.qemu/test_wayland_p29_online.py --hvf --output /tmp/ew-p29-online
```

QEMU 使用临时磁盘和受限的 guestfwd 测试网络，固定响应两页 HTML。已验证真实 HTTP、相对链接、前进后退、刷新、HTTPS 失败页、无无线设备的按钮及键盘重扫。测试不开放宿主监听端口。主机 NSH 测试用模拟服务覆盖无线列表排序、密码清空、失败重试、成功后切换网络、翻页及错误页重试。未验证物理 Wi-Fi 关联。
