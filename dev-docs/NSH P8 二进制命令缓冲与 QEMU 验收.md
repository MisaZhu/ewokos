# NSH P8 二进制命令缓冲与 QEMU 验收

[Gallery 逐项对照](../dist/nsh-xwin/p8/p8.html) · [原生提交计数](../dist/nsh-xwin/p8/commands.csv) · [逐帧数据](../dist/nsh-xwin/p8/p8-frames.csv) · [分组统计](../dist/nsh-xwin/p8/p8-summary.csv) · [连续操作基准](../dist/nsh-xwin/p8/stages.csv)

## 验收结果

两版均通过 Gallery 75/75，108 次原生控件命中及操作一致。每页执行一条代表性操作，验证结果状态或像素，覆盖范围有限。Sound 播放 tap.wav，实际写入 25,896 字节 PCM，没有独立结果重绘。其余 74 页均在结果帧确认命令提交。两轮 xprocs 各采样 14 次、32 个进程，完成暂停恢复、内存及 PID 排序、搜索清空、滚动翻页、核心过滤、详情和历史检查。

交互后 9 页采样哈希有差异。对比 [P7 Keyboard](../dist/nsh-xwin/p8/before/pages/74-Keyboard.png) 和 [P8 Keyboard](../dist/nsh-xwin/p8/after/pages/74-Keyboard.png)，内容区 125 个变化像素集中在两处计数，Repeats ignored 从 3 变为 4，Parent saw 从 5 变为 6，长按时多一次重复事件。两边均显示按住右方向键。URL scheme 和 Standard APIs 的时间戳、UUID 等动态值也影响状态对照。Shader、Video、DataTable、Stocks、Tailwind、Animations 存在动态画面，PNG 与紧随其后的像素采样也可能处于不同帧。未证明逐像素一致。

在有结果重绘的 74 页中，原生端收到 4,976 条记录、40,169 个属性、237,736 字节整数命令和 10,548 个引用。对同一批已变化记录，按每条 14 个属性的完整格式估算，少写了 42.34% 的属性。这个比例衡量掩码的效果，不能等同于 QuickJS 总耗时或内存降幅。

以下均为同轮 P7 → P8 的 P95，单位 ms。Gallery 以 4 个并行 QEMU HVF 客体运行。交互期包含异步帧，结果帧每页最多一帧。提交阶段含 JS 比较、编码、原生绑定和重绘。分位数不可相加。

| 场景 | 帧数 | 布局 | 提交 | Render |
|---|---:|---:|---:|---:|
| Gallery 启动 | 489 → 474 | 1.199 → 1.495 | 11.349 → 10.998 | 26.460 → 27.082 |
| Gallery 交互 | 144 → 139 | 1.017 → 1.392 | 4.608 → 4.714 | 14.224 → 16.469 |
| Gallery 结果 | 74 → 74 | 1.293 → 1.475 | 4.289 → 3.391 | 16.136 → 18.618 |
| Tree 开合 | 20 → 20 | 2.064 → 4.155 | 3.270 → 4.488 | 18.125 → 20.449 |
| Scroll 缩放 | 20 → 20 | 1.950 → 1.967 | 2.545 → 2.763 | 20.689 → 21.067 |
| xprocs 混合操作 | 36 → 36 | 0.613 → 0.597 | 5.676 → 6.342 | 16.665 → 16.594 |
| xprocs 连续排序 | 150 → 150 | 0.045 → 0.044 | 1.265 → 1.605 | 3.018 → 3.194 |
| Switch 连续切换 | 150 → 150 | 0.398 → 0.414 | 0.330 → 0.534 | 3.491 → 3.317 |

Gallery 结果帧的提交 P95 降低约 21%，绘制准备 P95 从 7.774 增至 10.870 ms。交互期 100/139 帧 Render 超过 5 ms，Input、Keyboard 和 Scroll 各有一帧布局超过 1.5 ms。Tree 与 Scroll 各 20 帧全部超过 5 ms，分别提交 10,131 和 4,860 条记录。Tree 结构变化仍须重建原生层级，Scroll 仍处理大量移动控件。xprocs 混合操作有 35/36 帧 Render 超过 5 ms。当前证据无法证明端到端普遍提速。

连续操作共 300 帧全部命中二进制提交，Render 均在 5 ms 内。三轮窗口 CPU 中位数，排序为 40.19% → 40.24%，切换为 98.72% → 98.52%。对应堆峰值增加 224 KiB 和 720 KiB。事件消费 P95 的三轮中位数分别为 16.760 → 16.710 ms、17.525 → 17.663 ms。这里的约 60 次/秒是基准吞吐，不能代表屏幕实际帧率。

[第一版](../dist/nsh-xwin/p8/first/stages.csv) 在排序和切换中的提交中位数为 1.068、0.294 ms。加入单行直写、内联保存和批量暂存后降到 1.005、0.258 ms。P7 为 0.924、0.267 ms。下一步优先分开测量 JS 构建和编码、原生快照和解码、绑定及重绘，定位排序和结构变化的额外开销。

[反序复测](../dist/nsh-xwin/p8/reverse/stages.csv) 先运行 P8，再运行 P7，各增加 300 次操作。下表仍按 P7 → P8 排列。

| 反序场景 | 提交 P50 ms | 提交 P95 ms | Render P95 ms | Render 超过 5 ms |
|---|---:|---:|---:|---:|
| xprocs 排序 | 0.921 → 1.032 | 1.173 → 1.488 | 2.886 → 3.393 | 1 → 0 |
| Switch 切换 | 0.274 → 0.280 | 0.556 → 0.371 | 3.320 → 3.925 | 0 → 1 |

排序的提交 P95 两轮均增加约 27%，存在可复现的回退。Switch 提交 P95 的变化方向随轮次改变。两轮合计每版各有 1/600 帧超出 5 ms，不能据此判断为稳定 60 FPS。

## 第七章的实现范围

[JS 编码](../system/xwin/apps/nsh/res/runtime.js) 与 [原生解码、绑定和重绘](../system/xwin/apps/nsh/widgets.cpp) 使用进程内协议。运行时检测 `nativeXwinCommands === 1`，通过原来的 `nativeXwinBatch` 同步提交。旧宿主、旧运行时和调试观察器仍可使用数组接口。此改动不涉及 xserverd、显示驱动、系统 IPC 或设备配置。

首帧建立基线。后续只检查重建候选和原生事件触及的槽位，按绝对 ID 和属性掩码发送。控件拒绝用户编辑时，即使掩码为零也要重新绑定。动画在原地改写裁剪框前记录变化。缓存丢失时重发全帧，结构变化仍可能触发原生树遍历。损伤计算和呈现沿用 P7。

| 数据 | 约定 |
|---|---|
| `cmd` | 复用 Int32Array 的 ArrayBuffer，按宿主字节序读取。前四个字为 0x4e534801、有效字数、命令条数、引用数 |
| 命令 | ID、掩码、按位序排列的整数。位 1 为父 ID，位 2 为控件类型，位 3 至 10 为边界和裁剪，位 11 为标志，位 12 至 14 为文本、绘制描述和元数据 |
| `refs` | 类型、文本、绘制描述和元数据按掩码顺序进入平铺引用表，其后是本条命令的行文本。JS 提交后清空引用，原生端持有需要重放的值 |
| 位 15 | 扩展位 13。附带矩形数、文本行数、每个矩形的长度和数值、每行的四个数值。矩形支持 6、8、9、29 项，含渐变和样式效果 |
| 上限 | 4,096 个槽位、262,144 个字、65,536 个引用。JS 对单控件超过 256 条绘制记录或剩余预算不足的情况保留绘制对象读取路径 |

原生端先复制有效命令区，防止读取 JS 引用期间源缓冲被修改。完成长度、掩码、重复 ID、父子关系和绘制范围检查后再安装记录。单个普通矩形或单行文字内联保存，稳定更新批量分配临时记录，未变化的绘制数据随槽位保留。绑定和绘制期间的 JS 异常仍依赖缓存失效恢复，已经画出的像素没有事务回滚。

JS 端仍保留控件元组用于比对、兼容和观察。图标、元数据、滚动参数等仍可能读取 JS 属性，文本还需要转换。命令字节数只包含有效整数区，不能用它估算全部内存流量。字段数将整个绘制描述计为一个字段。

## 正确性检查

- [JS 差分测试](../system/xwin/apps/nsh/tests/widget-commands.js) 逐条重建控件并对照旧元组，覆盖中文、空更新、增删、缓存失效、复用和旧宿主。共通过 [28 项 Node 测试](../dist/nsh-xwin/p8/qa/node.log)。
- [QEMU ABI 测试](../porting.qemu/test_nsh_sparse.py) 直接传入不含旧元组的命令，覆盖短缓冲、错误版本、计数不符、非法掩码、截断绘制数据、覆盖源缓冲和混用旧接口。[客体日志](../dist/nsh-xwin/p8/qa/abi.log)
- 未加布局探针的构建还通过了 [22 项键盘检查](../dist/nsh-xwin/p8/qa/keys.out)、[菜单、树和滑块](../dist/nsh-xwin/p8/qa/controls.log)、[多窗口、托盘及全局快捷键](../dist/nsh-xwin/p8/qa/windows.log)、[xprocs 布局](../dist/nsh-xwin/p8/qa/layout.log)、[独立 TSX 应用](../dist/nsh-xwin/p8/qa/custom.log) 和 [6 次双区域更新](../dist/nsh-xwin/p8/qa/regions.log)。

## 复测方式

在独立的 P7、P8 镜像副本中分别执行。先用普通构建验证 ABI，再按 `porting.qemu/nsh_layout_probe.py` 文件头说明在副本里加入探针、重新编译并同步客体二进制和 runtime.js。每版的输出分别放到 before、after。连续基准单独使用 `BENCH_TRACE=stages` 构建，按 `--order batch-only --repeats 50` 运行三轮，输出到 stage1、stage2、stage3。

```sh
# 此项要求 P8 普通构建
python3 porting.qemu/test_nsh_sparse.py --hvf --commands --log abi.log
# 使用布局探针构建
python3 porting.qemu/test_nsh_p5_repeat.py --hvf --timeout 42 --output repeat
python3 porting.qemu/test_nsh_gallery_all.py --hvf --xwin --interact --jobs 4 --timeout 95 --output pages
python3 porting.qemu/test_xprocs_nsh.py --hvf --output xp
# 整理到工作区后汇总
P=dist/nsh-xwin/p8
python3 porting.qemu/report_nsh_stages.py "$P"
python3 porting.qemu/report_nsh_gallery.py "$P/before/pages"
python3 porting.qemu/report_nsh_gallery.py "$P/after/pages"
python3 porting.qemu/report_nsh_p5.py "$P" --p8
```
