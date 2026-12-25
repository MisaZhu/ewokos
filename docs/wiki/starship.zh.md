# EwokOS 的 Starship 提示符

按 **Alt+Enter** 打开 [Foot](foot.zh.md)。图形终端和 [tmux](tmux.zh.md) 的交互 Shell 默认使用彩色双行提示符，串口和脚本沿用原来的行为。

进入项目目录后，第一行按实际检测结果显示目录、Git 分支、项目类型、包名和版本。
第二行的 `>` 在命令成功时为绿色，失败时为红色。运行 `sleep 3` 可以看到耗时。
管道使用最后一级的退出状态，后台命令只反映启动结果。

在当前 Shell 执行 `export EW_STARSHIP=0` 切回传统提示符，执行 `export EW_STARSHIP=1` 恢复。
`starship init ewok` 会打印启用命令。要预览失败或窄屏效果，可以运行

```sh
starship prompt --status 1 --cmd-duration 2432 --terminal-width 48
```

## 自定义

编辑 `~/.config/starship.toml`，也可用 `export STARSHIP_CONFIG=/home/misa/theme.toml` 指定文件。
每次绘制时读取配置，保存后按回车即可查看。以下配色不依赖图标字体。

```toml
add_newline = false
format = "$directory$git_branch$package$cmd_duration$line_break$character"

[directory]
style = "bold #4bbde9"
truncation_length = 3
truncation_symbol = ".../"
home_symbol = "~"

[git_branch]
symbol = "git:"
style = "#e483d7"

[package]
style = "#eac362"

[cmd_duration]
min_time = 700
style = "#bd93f9"

[character]
success_symbol = "[OK>](#49db83)"
error_symbol = "[ERR>](#fe485e)"
```

默认 `$all` 按顺序展开为 `$directory$git_branch$language$package$cmd_duration$line_break$character`。
去掉 `$line_break` 可改成单行。模块可用 `disabled = true` 关闭。
耗时阈值以毫秒为单位，默认为 2000。

## 兼容范围

这是以 [Starship 配置](https://starship.rs/config/) 为参考的 EwokOS 原生实现。
Shell 直接调用渲染函数，无须另起进程。上游依赖 Rust 标准库，现有系统使用的
`aarch64-unknown-none` 目标只有裸机 Rust 支持。

- 从当前目录向上最多检查 32 层，识别 Git 分支、工作树和游离 HEAD 短哈希。未计算文件改动、领先或落后数量。
- 按顺序读取当前目录的 `package.json`、`Cargo.toml`、`pyproject.toml` 或 `go.mod`，取首个匹配文件前 4096 字节。显示清单声明的项目版本，不探测运行时版本。
- 支持上述常用配置项和简单字符串、整数、布尔值，配置文件上限 16 KiB。未实现完整 TOML、上游全部模块、复杂格式表达式或自定义命令。

从仓库根目录运行 `python3 -B porting.qemu/test_wayland_starship.py --output /tmp/starship-check` 验证默认配置和自定义配置。测试使用临时镜像与示例仓库。
