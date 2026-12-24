# P19　插件与桌面扩展

## 目标

让用户从桌面安装、更新、停用和卸载顶栏模块，切换配色并在启动器中找到模块注册的应用。配置可以导出、编辑和热加载。无效配置、失效的数据源和锁屏都需要有明确的处理路径。需求见 [Omarchy 路线图第 7 节](Wayland-Omarchy.md#p19插件与桌面扩展)。

本阶段采用一个声明式扩展槽。模块提交数据描述，常驻 NSH Shell 根据经过验证的状态绘制界面。此选择将插件的权限限制在桌面提供的操作范围内。没有动态库加载、任意 JS 执行、后台命令或原始输入接口。应用注册只引用 [应用注册表](../system/xwin/apps/ewwayd/app-registry.h) 中已存在的目标。

## 构建

沿用 [P17](Wayland-P17.md) 的独立桌面开关，在分支根目录运行。如需外置 ewebview SDK，请设置 `EWEBVIEW_DIR`。

```sh
make -j8 -C porting.qemu/system wayland-sd ARCH=aarch64 NSH=yes P12=yes P15=yes P17=yes
make -C porting.qemu/system wayland-verify ARCH=aarch64
```

## 使用和验证

点左上角问号，再点 **Plugins / 插件**，或按 **Ctrl + Alt + P**。原 P17 自定义绑定优先。按 Esc 或点关闭退出。初始状态为空，不主动改变用户顶栏。管理按钮和标题支持中英文，内部状态提示沿用英文。

| 键 | 操作 | 结果 |
|---|---|---|
| 1 | 安装 | 安装内置 `desk.clock` v1，顶栏显示 Local 和系统时间。按 Alt + Space 搜索 Notebook 可以启动便笺 |
| 2 | 更新 | 把内置示例从 v1 升到 v2，标签变为 Time。自定义模块通过导入更新 |
| 3 / 4 | 启用 / 停用 | 启用时重新连接数据源，停用时撤销别名和主题，已打开的应用继续运行 |
| 5 | 卸载 | 清空槽位及主副两份安装记录，保留用户主动导出的文件 |
| 6 | 导入 | 校验并立即应用 `~/Plugins.json`。文件变化后需主动导入，不在后台轮询文件 |
| 7 | 导出 | 将当前清单写到 `~/Plugins.json`，会覆盖该路径已有的可写普通文件，导出前先另存要保留的编辑稿 |
| 8 | 恢复 | 从校验通过的备份重建当前安装状态。备份保存最近一次有效状态，不提供历史版本列表 |
| 9 | 主题 | 撤销或重新应用插件配色。此开关只影响当前激活期间，重新加载会依据清单重建 |

**操作示例**　安装后导出，在文件管理器中打开家目录下的 `Plugins.json`，把 `label` 改成 `Office`，保存后按 Ctrl + Alt + P、6。顶栏立即显示新的标签，常驻 Shell 无需重启。若要换用不同 ID，请先卸载当前模块。窄屏状态区空间不足时只显示数值。

## 清单格式

```json
{
  "api": 1,
  "id": "desk.clock",
  "version": 1,
  "enabled": 1,
  "source": "clock",
  "permissions": 13,
  "label": "Local",
  "app": "notes",
  "alias": "Notebook",
  "accent": "#935322"
}
```

- 清单为小于 512 字节的扁平 JSON 对象。仅允许可打印 ASCII 字符串，不支持反斜杠转义。拒绝重复字段、未知字段、嵌入 NUL、非整数和尾随数据。文件必须是当前用户拥有的普通文件，组和其他用户均无写权限。
- `api` 固定为 1，`version` 为 1–65535 的整数，`enabled` 为 0 或 1。`id` 匹配 `[a-z][a-z0-9.-]{0,22}`，`label` 长 1–15 字节。同 ID 支持同版本重载和升级，拒绝降级。
- `permissions` 必须与所用功能完全匹配。时钟 `clock` 为 1，电池 `battery` 为 2，两者选一。注册应用加 4，安装配色加 8。示例为 1 + 4 + 8。只有电量显示的模块可使用 `{"api":1,"id":"desk.power","version":1,"enabled":1,"source":"battery","permissions":2,"label":"Power"}`。
- `app` 和 `alias` 成对提供，或一起省略。目标是现有应用键，排除 desktop。别名最多 23 字节，允许英文字母、数字、短横线及单个内部分隔空格，不能与内置应用键或英文名称冲突。只有目标可用时才显示入口。卸载不会删除目标应用。
- 可选的 `accent` 使用 `#RRGGBB`，作用于 P16 的强调色、焦点和选区。优先保留用户主题，对比度不满足条件时尝试浅色或深色预设。原有主题文件保持不变，用户手动应用或重新载入 P16 主题优先。P19 暂不加载外部字体、图标或壁纸包。

## 运行边界与恢复

[插件管理器](../system/xwin/apps/ewwayd/plugins.c) 只通过本地管理面板接收变更。合成器向受信任的常驻 Shell 提供经过校验的模块数据。[NSH 渲染器](../system/xwin/apps/nsh/res/resident.tsx) 在顶栏现有区域绘制模块，沿用控制中心的点击目标。别名点击需经合成器再次核对来源、当前权限及目标。锁屏和待机时停止处理插件操作，回退到原生界面时保留系统入口。

模块复用桌面服务的时钟或电池快照，不创建外部进程。最多每秒检查一次数据源健康状态，连续三次不可用时隔离模块、撤销订阅、别名和配色。用户可以重新启用以重试，或停用以跨会话保留停用选择。运行时故障标志不会写回清单。

安装状态保存在 `~/.ewwayd-plugin-v1` 和 `~/.ewwayd-plugin-v1.bak`。导入失败保留当前状态。EwokOS 文件改名涉及复制和删除，保存采用备份、主文件写入、逐字节回读和刷新备份的顺序，启动时优先验证主文件，损坏则检查备份。卸载把两份记录都写成带换行的 null，避免旧安装被重新加载。两份都损坏时按空槽位启动。

## QEMU 复测

AArch64 QEMU / HVF，使用临时磁盘。触摸回放在单独的系统副本内构建，发布镜像不提供注入入口。下面的复制命令适用于支持写时复制的 macOS 文件系统。

```sh
qa=$(mktemp -d)
for suite in core ui assets
do
    python3 -B "porting.qemu/test_wayland_p19_$suite.py" --hvf --output "$qa/$suite" || exit 1
done
cp -cR system "$qa/system"
make -j6 -C "$qa/system/xwin/apps/ewwayd" ARCH=aarch64 HW=virt EW_P5_TRACE=yes EW_P7_INJECT=yes all
python3 -B porting.qemu/test_wayland_p19_touch.py --hvf \
    --inject "$qa/system/build_aarch64/virt/rootfs/apps/ewwayd/ewwayd" --output "$qa/touch"
for suite in plugins assets
do
    cc -std=c11 -Wall -Wextra -Werror "system/xwin/apps/ewwayd/tests/p19-$suite.c" -o "$qa/$suite-test" &&
        "$qa/$suite-test" || exit 1
done
node system/xwin/apps/nsh/tests/p15-resident.js
```

### 2026-12-24 结果

`release-vv49s_fa` 通过发布校验，QEMU 2560×1440、200% 缩放。未连接真机。

| 专项 | 实际结果 |
|---|---|
| 核心管理 | 同一临时盘连续启动四次。拒绝未声明应用权限的清单，保留 v2；核对导出内容，破坏主文件后从备份加载；导入电池示例，数据源缺失触发隔离，拒绝主题操作；停用后重启仍停用，卸载后破坏主文件再重启仍为空 |
| 顶栏 | 比较 Local、Time、停用、启用和卸载时的像素。升级期间常驻 Shell 只启动一次。锁屏后快捷键不能触发插件操作 |
| 注册和配色 | 从 Notebook 启动便笺。检查活动工作区颜色在 #2462BE 与 #935322 间切换。卸载后别名搜索恢复为空，已启动的便笺能正常关闭 |
| 触摸 | 经问号入口执行安装、更新、停用、启用、撤销配色、导出、卸载、导入、再次卸载 |
| 主机 | 470 个常驻界面快照，绘制指令峰值 268。验证 87% 模拟电量、窄屏显示、权限匹配、同名冲突、采样频率、版本、故障与订阅释放 |

跨重启测试发现早期卸载记录缺少换行，已修正并增加两份文件的精确内容断言。QEMU 无电池数据，正常电量显示仅使用主机模拟值验证。集成期间另验证 P15 多档缩放和恢复、P16 主题和设置、P17 键盘、拼音及模式。最终构建回归 P17 触摸手势以及 P18 工具、截图、日常应用和触摸操作。
