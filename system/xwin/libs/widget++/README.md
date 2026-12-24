# Widget++ 原生工具类样式

Widget++ 在 C++ 中解析 Tailwind 风格的类名。原生应用只需要链接 Widget++，无需 QuickJS 或浏览器。未设置样式的控件继续使用原有绘制路径。升级后请用同一套头文件和静态库重新编译依赖 Widget++ 的 C++ 应用，Widget 的对象布局已改变。

## 原生应用

已有的 RootWidget 可以使用 `setClass("flex-row items-center gap-3 p-4 bg-surface")`。在普通横向或纵向容器中，给 LabelButton 设置 `setClass("w-32 h-11 rounded-xl bg-accent text-on-accent hover:bg-blue-600 active:bg-blue-700 disabled:opacity-50 transition-colors duration-150")`，然后像往常一样添加子控件。调用 `setClass(nullptr)` 可移除样式。JSON 属性名为 `class`。

使用 `root.setStyleTheme(true)` 切换深色。定制配色时，先用 `StyleTheme::defaults(true)` 获取调色板，再修改其 ARGB 字段并传给 `root.setStyleTheme(true, &palette)`。窗口显式选择明暗模式。背景色过渡由 WidgetWin 的定时器驱动，可用 `setTimer(60)` 请求更新。

## 类名与支持范围

| 能力 | 用法与约束 |
| --- | --- |
| 尺寸与间距 | `w-full h-10 min-w-12 p-2.5 px-[11px] gap-3`，数字间距基数为 4，方括号表示像素 |
| 排列 | `flex-row flex-col flex-1 items-center justify-between`，原生 Container 保留 FIXED 布局的位置控制 |
| 网格 | `grid grid-cols-2 md:grid-cols-4`，1 到 32 列。原生分配等宽等高单元格，TSX 由 Taffy 分配等宽列 |
| 颜色 | `bg-blue-500 text-white border-line bg-[#007aff] bg-black/50`，主题角色包括 surface、primary、secondary、accent、on-accent、line |
| 绘制 | `text-sm font-semibold text-center border rounded-lg bg-gradient-to-r from-indigo-500 via-blue-500 to-sky-500` |
| 变体 | `hover:`、`active:`、`focus:`、`disabled:`、`dark:` 可组合，断点 sm、md、lg、xl、2xl 分别对应窗口宽度 640、768、1024、1280、1536 |

状态条件更多的规则优先。同等条件下按状态位优先级、断点、书写顺序确定属性。需要深色悬停时直接用 `dark:hover:bg-blue-700`。动态字符串按内容、状态、断点和调色板缓存，运行时跳过未知类。

原生内置绘制覆盖 RootWidget、Blank、Label、Button 和 LabelButton。自定义控件可在绘制时调用 `computedStyle()` 读取样式，未绑定时返回空指针。

## 组合选择器

样式表把选择器映射到工具类字符串。原生应用通过 `RootWidget::setStyleSheet` 绑定 `StyleSheet`，规则数组和字符串需要在绑定期间保持有效。类型选择器使用控件名称，例如 LabelButton，ID 对应 `setName`。传入空表可解除绑定。TSX 在 View 上使用 `styleSheet` 对象，作用域包含当前 View 和后代。ID 来自 id 或 testID。参见 [Effects.tsx](../../apps/nsh/tests/Effects.tsx) 和 [原生测试](tests/style-smoke.cc)。

| 用途 | 选择器示例 |
| --- | --- |
| 组合、后代、直接子元素 | `#settings .panel > LabelButton.action` |
| 相邻与后续兄弟 | `#save + Label`、`.peer:disabled ~ .caption` |
| 属性 | `[name="save"]`、`[class~="item"]`、`[id^="row-"]` |
| 结构与状态 | `.item:nth-child(2n+1)`、`:last-child`、`:checked`、`:focus` |
| 选择器列表、筛选 | `:is(.primary,.secondary):not(:disabled)`、`:where(#tools) > *` |

匹配的规则按选择器权重和定义顺序合并，再追加元素自身的类名。也可使用 `first:`、`last:`、`odd:`、`even:`、`group-hover:`、`group-active:`、`peer-checked:` 等变体。每个作用域最多合并 128 条规则，单个选择器上限 2048 字节，匹配器限制递归深度和回溯次数。仅实现选择器与工具类映射，不加载浏览器 CSS 文件。

## 渐变、阴影与动画

- `bg-radial from-white to-blue-600 to-70%` 从中心向外扩散。`bg-conic from-red-500 via-green-500 to-blue-500` 从正上方顺时针插值。支持一个可选中间色。
- `shadow-lg shadow-black/20`、`inset-shadow-sm` 或 `shadow-[0_6px_20px_rgba(16,20,30,0.08)]` 设置单层外阴影或内阴影。外阴影受祖先裁剪区域约束。
- `animate-spin`、`animate-ping`、`animate-pulse`、`animate-bounce` 为四种内置循环动画。`animate-none` 关闭动画。使用 `transition-colors duration-300` 在状态切换时插值背景、文字和边框颜色。支持 `rotate-12 skew-x-6 scale-90` 等盒子变换。
- 原生动画依赖窗口定时器。变换作用于控件盒子，不会将整棵子树或字形作为一张纹理旋转，点击检测仍以布局矩形为准。溢出动画或阴影变化可能触发原生整窗重绘。暂不解析自定义 CSS 关键帧。

## nsh-xwin

在 TSX 的 View 或 Text 上使用 `class` 或 `className`，同时指定时优先使用 `class`。例如 `<Text class="text-sm text-primary dark:text-white" style={{ fontSize: 16 }}>EwokOS</Text>` 最终字号为 16。显式 style 优先。布局沿用 Taffy，明暗模式来自 NSH 的 colorScheme。TSX 可以使用绝对定位、换行和溢出裁剪，原生横竖容器未实现这些类。使用 `renderer="nsh-xwin"` 启用 Widget++ 绘制与动画。TSX 负责调度和计算颜色过渡的中间值，原生绘制器处理渐变、阴影及动态盒子。

## 构建时预编译与测试

在本目录运行以下命令。stylec 在构建机上运行，生成的头文件用于目标端。

```sh
make ARCH=aarch64 HW=virt test-style
aarch64/stylec PrimaryAction 'bg-accent hover:bg-blue-600 text-white rounded-xl px-4' > PrimaryAction.h
```

在应用中包含生成的头文件并调用 `button->setStyle(PrimaryAction)`。预编译保留状态和断点，跳过运行时字符串解析。样式操作数组必须在控件使用期间保持有效。更改样式引擎版本后重新生成头文件。遇到不支持的类名，stylec 会退出并返回错误。

准备好 virt 系统库后运行 `make ARCH=aarch64 HW=virt`，再运行 `make -C tests ARCH=aarch64 HW=virt`。在 EwokOS 中运行生成的 `style-smoke`，成功时串口输出 `WIDGET_STYLE_OK`。测试覆盖控件布局、事件、损伤范围、主题、过渡和渐变像素。
