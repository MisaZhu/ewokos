# 在 Foot 中使用 tmux

按 **Alt+Enter** 打开 Foot，输入 `tmux new -s dev`。绿色状态栏显示会话名和窗口，星号标出当前窗口。

1. 先按 **Ctrl+B**，松开后按 **%**（Shift+5），左右各有一个独立 Shell。
2. 在右边运行 `ls`。按 **Ctrl+B** 再按 **左方向键**，回到左边。
3. 按 **Ctrl+B** 再按 **d**，回到外层 Shell。此时可以关闭 Foot。
4. 重新打开 Foot，用 `tmux ls` 查看会话，输入 `tmux a -t dev` 接回原来的分屏。

分离后，后台程序在本次开机期间继续运行。退出最后一个 Shell 会结束会话。
窗口和分屏共用会话服务的启动目录，每个 Shell 可以独立切换目录。

## 外层 Shell 命令

| 命令 | 操作 |
| --- | --- |
| `tmux` | 新建并进入自动编号的会话 |
| `tmux new -d -s dev` | 在后台创建 dev |
| `tmux ls` | 查看当前用户的会话和客户端数 |
| `tmux has-session -t dev` | 用退出码检查会话是否存在 |
| `tmux attach -t dev` | 连接 dev，可从多个 Foot 标签连接 |
| `tmux detach-client -t dev` | 断开 dev 的所有客户端，保留会话 |
| `tmux kill-session -t dev` | 结束 dev 及其分屏 |
| `tmux kill-server` | 结束当前用户的所有 tmux 会话 |

## 会话内快捷键

每项先按 **Ctrl+B**，松开后再按表中的键。

| 按键 | 操作 |
| --- | --- |
| `%` / `"` | 左右 / 上下分屏 |
| 方向键 / `o` / `;` | 切换到相邻 / 下一个 / 上次的分屏 |
| Ctrl+方向键 | 调整分屏大小 |
| `z` / 空格 | 切换最大化 / 轮换布局 |
| `q` / `x` | 显示分屏编号 / 确认关闭分屏 |
| `c` / `,` / `&` | 新建 / 重命名 / 确认关闭窗口 |
| `n` / `p` / `l` | 下一个 / 上一个 / 上次的窗口 |
| `0`–`9` / `w` | 按编号选择窗口 / 打开窗口列表 |
| `[` / `]` | 进入复制模式 / 粘贴会话缓冲区 |
| `:` / `?` | 输入命令 / 查看按键帮助 |
| `d` / Ctrl+B | 分离客户端 / 向程序发送 Ctrl+B |

复制模式中用方向键移动，按空格开始选取，回车复制，按 `q` 取消。
命令提示符支持常用操作，例如 `split-window -h`、`new-window -n logs`、`select-window -t 0`。
Foot 的 Ctrl+Shift+T 仍然创建终端标签，与会话里的窗口相互独立。

## 兼容范围

`/bin/tmux` 是 EwokOS 原生兼容实现。它使用系统 IPC 和虚拟终端驱动，复用
[Foot](foot.zh.md) 的终端解析器。每个会话最多 16 个分屏（所有窗口合计）、8 个客户端。
会话名为 1 至 32 个英文字母、数字、下划线或连字符。多客户端共享焦点和布局。
当前未引入上游 tmux 的服务协议、完整命令脚本、`.tmux.conf` 或插件系统。

## 验收

从仓库根目录运行下列命令。第一项重放终端内容并检查布局和按键。
第二项需要已构建的 Wayland 镜像和内核，使用临时磁盘，不改变正在运行的桌面。

```sh
(cd system/basic/bin/tmux && c++ -std=c++17 -I. mux.cpp tests/mux_test.cpp -o /tmp/mux-test && /tmp/mux-test)
python3 -B porting.qemu/test_wayland_tmux.py --output /tmp/tmux-check
```
