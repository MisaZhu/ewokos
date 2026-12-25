# EwokOS 终端工具

在 Ewok Wayland Desktop 按 `Alt+Enter` 打开终端。以下命令由 EwokOS 原生程序和
`/bin/shell` 内建命令提供，操作参考 [Omarchy Shell Tools](https://github.com/omacom/omarchy/blob/quattro/manual/27-shell-tools.md)。
基本系统安装文件工具和交互命令，网络构建另含下载器。

使用 [tmux](tmux.zh.md) 可以在多个分屏中独立运行这些命令，并在关闭终端后接回会话。
图形 Shell 默认使用 [Starship 彩色提示符](starship.zh.md)，可自定义配色和模块。

运行 [btop](btop.zh.md) 可以查看 CPU、内存、磁盘读写、网络和进程。

## 从一个例子开始

```sh
cd /etc
ff
```

输入 `init`，用上下键选中文件，在右侧查看预览。回车将路径打印到终端，
Esc 取消。按 `Ctrl+R` 打开当前 Shell 的历史记录，输入部分字符即可筛选。
第一次回车把结果放回命令行，检查或编辑后再次回车执行。

```sh
cd
cd etc
pwd
```

交互式 `cd` 优先使用实际存在的目录，找不到时才按单个名称片段匹配
`~/.ewok-jumps` 中最近访问过的 64 个目录。脚本不会根据历史猜测路径。
可信项目的本地命令用 `bin/tool` 或 `./bin/tool` 显式调用，Shell 不把项目的
`bin` 自动加入 PATH。

## 命令速查

| 命令 | 用途 |
| --- | --- |
| `ff -H` | 递归选择文件，包含隐藏项。最多收录 8192 个候选，最多扫描 32 层目录 |
| `ff --filter prsn` | 按顺序模糊匹配字符，打印匹配路径 |
| `fd . /etc \| fzf -f init` | 对管道传入的候选行做非交互筛选 |
| `ls`、`eza` | 在终端显示颜色和文件类型标识。用 `--no-icons` 隐藏标识 |
| `lt`、`lsa`、`lta` | 分别显示两层目录树、包含隐藏项的列表、包含隐藏项的两层树 |
| `fd person.rb . -H` | 在当前目录树中按名称查找，包含隐藏项 |
| `rg -in Controller app/` | 递归检索文件内容，忽略大小写并显示行号。加 `-l` 只显示文件名 |
| `bat /etc/init.rd` | 显示行号和基础词法配色。翻页时按 q 退出，`-p` 输出纯文本 |
| `tldr tar`、`tldr --list` | 查看 48 个离线主题中的示例或列出已收录的命令。示例不会安装软件 |
| `try parser` | 在 `~/Work/tries` 创建或进入当天的实验目录 |
| `try` | 用选择器重新进入实验目录 |

`fd` 和 `rg` 使用 POSIX 扩展正则。用 `-F` 做字面匹配，`-H` 搜索隐藏项。
递归有 48 层深度限制，`rg` 限制单行约 1 MiB。工具覆盖常用参数，
不能直接套用上游软件的全部配置和选项。

离线虚拟机未校时时，实验目录使用 `undated-` 前缀。可在当前 Shell 中先运行
`export TRY_DATE=2028-02-29` 指定实验日期。这个变量只影响实验目录命名。

## 下载视频

使用 `yt-dlp URL` 把视频保存到当前目录。需要可用的 IPv4 网络，
HTTPS 还需要正确的系统时间和随镜像安装的 `/etc/yt-dlp.pem`。
支持 HTTP(S) 视频直链和 YouTube 页面中公开给出的直接音视频合流地址，
在这些合流中按分辨率选择。遇到重名会尝试添加数字后缀。
单文件上限为 2 GiB 减 1 字节。暂不支持需要解析签名的流、音视频分轨合并、
登录、播放列表和上游 yt-dlp 的其他站点适配器。

## 验收

在仓库根目录运行下列命令。QEMU 测试需要已构建的 AArch64 内核和
[Wayland 发布树](37-wayland.zh.md)，在临时磁盘中运行。

```sh
sh system/basic/bin/filetools/tests/run.sh
sh system/basic/bin/fuzzy/test.sh
sh system/network/bin/yt-dlp/tests/run.sh
python3 -B porting.qemu/test_shell_tools.py
python3 -B porting.qemu/test_shell_download.py
```
