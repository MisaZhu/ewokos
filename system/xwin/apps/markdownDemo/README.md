# Markdown Demo：Widget++ Markdown 控件演示与开发教程

这是一个使用 `Widget++` 的 `Markdown` 控件渲染完整 Markdown 文档的原生应用。
它展示了 CommonMark / GFM 语法、图片、TeX 数学公式、SVG 流程图以及页面滚动，
并作为 `Markdown` 控件的使用教程。

## 1. 目录结构

```
system/xwin/apps/markdownDemo/
├── markdownDemo.cc     # 应用入口：加载 res/demo.md 并放入 Markdown 控件
├── Makefile            # 构建脚本，安装到 rootfs/apps/markdownDemo
├── res/
│   ├── demo.md         # 演示文档（覆盖全部语法）
│   ├── flowchart.svg   # SVG 流程图（渐变圆角框 + 箭头 + 矢量描边文字）
│   ├── ewok.png        # PNG 图片示例
│   └── icon.png        # 应用图标
└── README.md           # 本文档
```

## 2. 构建与运行

```sh
make -C system/gui/libs/font ARCH=aarch64 HW=virt
make -C system/xwin/libs/widget++ ARCH=aarch64 HW=virt
make -C system/xwin/apps/markdownDemo ARCH=aarch64 HW=virt
# 或者完整构建 QEMU X 根文件系统：
make -C porting.qemu/system ARCH=aarch64 x -j8
```

在 QEMU 桌面中从 `xapps` 打开 **markdownDemo**，或运行：

```sh
/apps/markdownDemo/markdownDemo
```

窗口大小 `1240×860`，上方是标题栏，下方白色圆角卡片就是 `Markdown` 控件。

## 3. 应用代码（markdownDemo.cc）

```cpp
string demoPath = X::getResFullName("demo.md");   // /apps/markdownDemo/res/demo.md
string resDir = demoPath;
size_t slash = resDir.rfind('/');
if(slash != string::npos)
    resDir = resDir.substr(0, slash);

string doc = readTextFile(demoPath);

Element view = root().flex().flex_col().gap_3().p_4().size_full().bg("slate-100");
Element bar = titleBar("Markdown Widget", "CommonMark · GFM · TeX math · SVG diagrams")
    .h_12().px_4().rounded_2xl().bg("slate-800").text_color("white");

Element mdEl = markdown(doc).flex_1().w_full().rounded_2xl().bg("white").p_6();
Markdown* md = mdEl.widgetAs<Markdown>();
md->setBasePath(resDir);   // 相对图片/SVG 路径的基准目录
md->setFontSize(15);       // 正文字号

view.children(bar, mdEl);
win.setRoot(static_cast<RootWidget*>(view.release()));
```

要点：

- `markdown(doc)` 是 `Widget/Ewui.h` 中的 EWUI 风格工厂，等价于
  `new Markdown(doc)`；
- `flex_1().w_full()` 让控件占满标题栏下方剩余空间；`bg("white").rounded_2xl().p_6()`
  同时控制背景、圆角和正文内边距（布局自动扣除内边距，滚动裁剪也以内容区为准）；
- `setBasePath(resDir)` 使 Markdown 中的 `![...](ewok.png)`、
  `![...](flowchart.svg)` 等相对路径能从应用 `res/` 目录解析；
- `setMarkdown(newDoc)` 可随时替换文档并回到顶部。

## 4. 在 `Markdown` 控件里使用各种语法

`res/demo.md` 按顺序演示：

### 4.1 标题与段落

```markdown
# EwokOS Markdown Widget

Welcome to the **Widget++ Markdown** renderer — a native C++ control for
CommonMark/GFM documents, with *emphasis*, ***bold italic***, ~~strikethrough~~,
`inline code` and [links](https://github.com/MisaZhu/EwokOS).
```

- `#`…`######`（ATX）与 `===` / `---`（setext）标题；
- 粗体、斜体、粗斜体、删除线、行内代码（等宽字体 + 粉色文字 + 浅灰圆角底）、链接（蓝色 + 下划线）、自动链接 `<https://...>`。

### 4.2 列表

```markdown
1. Ordered first
2. Ordered second
   - nested bullet *with emphasis*
   - nested bullet with `code`
3. Ordered third

- [x] Parse CommonMark blocks
- [x] Render GFM tables
- [ ] Add even more features
```

- 无序列表按嵌套层级使用 `•` / `–` / `·` 三种符号（indigo 强调色）；
- 有序列表按起始编号递增并右对齐在标记列；
- `- [ ]` / `- [x]` 任务列表绘制为圆角复选框（勾选为 indigo 填充 + 白色对勾）；
- 列表项中的段落、嵌套列表均递归排版。

### 4.3 引用、代码块与分隔线

````markdown
> Markdown is a plain text format for writing structured documents.

```cpp
Markdown* md = new Markdown(doc);
md->setBasePath(X::getResFullName("res"));
```
````

- 引用块左侧绘制 4px indigo 圆角竖条，正文使用 `slate-600`；
- 围栏代码块（```` ``` ```` 或 `~~~`）使用深色 `slate-900` 圆角背景，右上角显示语言标签，等宽字体逐行绘制并裁剪在代码块内。

### 4.4 GFM 表格

```markdown
| Feature | Syntax | Status |
| :--- | :---: | ---: |
| Heading | `# Title` | Done |
| Table | `\| a \| b \|` | Done |
| Math | `$x^2$` | Done |
```

- 支持 `:---` 左对齐、`:---:` 居中、`---:` 右对齐；
- 表头加粗并有 `slate-100` 圆角底色，偶数行斑马纹，行间分隔线，外框 8px 圆角边框；
- 单元格内支持行内代码、粗体、数学等行内语法；
- 列宽按内容自然宽度分配，超出可用宽度时按比例压缩并自动换行。

### 4.5 图片与 SVG 流程图

````markdown
![Ewok emblem](ewok.png)

![Markdown pipeline flowchart](flowchart.svg)

```svg
<svg xmlns="http://www.w3.org/2000/svg" width="200" height="64" ...>
  ...
</svg>
```
````

- `![alt](path)` 支持 PNG / JPEG / GIF，以及 `.svg` 文件（经 `libsvg`/plutosvg 渲染）；
  图片自动按内容宽度缩放并居中；加载失败时显示占位框与 alt 文字；
- ```` ```svg ```` 围栏块与 `<svg>...</svg>` 原始 HTML 块直接以矢量方式渲染
  （`svg_load_from_memory` → `graph_image_new_from_data(GRAPH_IMAGE_TYPE_SVG, ...)`），
  适合直接嵌入流程图；
- `res/flowchart.svg` 使用渐变圆角矩形、箭头路径及描边字形 `<path>` 绘制
  `MARKDOWN → PARSE → LAYOUT → RENDER` 流程（plutosvg 不依赖字体即可渲染路径）。

### 4.6 数学公式

行内公式：

```markdown
Inline math: $E = mc^2$, $\alpha^2 + \beta^2 = \gamma^2$,
$\frac{a+b}{2}$ and $\sqrt{x^2 + y^2}$.
```

块级公式（`$$...$$`、`\[...\]` 或 ```` ```math ```` 围栏块）：

```markdown
$$
\int_0^\infty e^{-x^2}\,dx = \frac{\sqrt{\pi}}{2}
$$

$$
\sum_{i=1}^{n} i^2 = \frac{n(n+1)(2n+1)}{6}, \qquad
\vec{v} = \frac{d\vec{r}}{dt}
$$

$$
\begin{pmatrix} a & b \\ c & d \end{pmatrix}
\begin{pmatrix} x \\ y \end{pmatrix}
= \begin{pmatrix} ax+by \\ cx+dy \end{pmatrix}
$$

$$
\lim_{x \to 0} \frac{\sin x}{x} = 1, \quad
\left( \frac{1}{n} \sum_{i=1}^{n} x_i \right)
$$
```

`MarkdownMath` 排版引擎支持：

| 类别 | 语法 |
| --- | --- |
| 分数 | `\frac{a}{b}`、`\dfrac`、`\tfrac`、`\binom{n}{k}` |
| 根号 | `\sqrt{x}`、`\sqrt[n]{x}`（矢量根号与上划线） |
| 上下标 | `x^2`、`x_i`、`x_i^2`、撇号 `f'` |
| 大型运算符 | `\sum_{i=1}^{n}`、`\prod`、`\lim`、`\max` 等显示上下限；`\int_0^\infty`、`\oint` 侧标 |
| 括号缩放 | `\left( ... \right)`、`\left[ \right]`、`\left\{ \right\}`、`\left| \right|` |
| 矩阵 | `matrix`、`pmatrix`、`bmatrix`、`Bmatrix`、`vmatrix`（`&` 分列、`\\` 换行） |
| 重音 | `\vec`、`\bar`、`\overline`、`\underline`、`\hat`、`\tilde`、`\dot`、`\ddot` |
| 文本/字体 | `\text{...}`、`\mathrm{...}`、`\mathbf{...}`、`\mathit{...}`、`\operatorname{...}` |
| 符号 | 希腊字母（`\alpha`…`\Omega`）、`\times \cdot \pm \le \ge \ne \approx \to \Rightarrow \in \subset \infty \partial \nabla \forall \exists \ldots` 等 |
| 间距 | `\,` `\:` `\;` `\!` `\quad` `\qquad` |

显示公式居中排版；行内公式按基线对齐并参与自动换行。

### 4.7 滚动交互

- 鼠标滚轮：每次 56px；
- 在控件内按下并拖动：1:1 跟随指针滚动；
- 右侧滚动条（6px 圆角滑块）：拖动滑块或点击轨道跳转；
- 聚焦后（点击控件）：`↑`/`↓` 60px、`Space` 翻页、`Home` 回到顶部、`End` 到底部；
- 内容高度随宽度自动重新布局，窗口缩放时滚动位置自动钳制。

## 5. 在自己的应用中使用 `Markdown`

1. 链接 `libwidget++`（与 `tailwindDemo` / `widgetLab` 相同，见 `Makefile`）；
2. `#include <Widget/Markdown.h>` 与 `<Widget/Ewui.h>`；
3. 用 `markdown(doc)` 创建控件并设置 Tailwind 样式类；
4. 调用 `setBasePath()` 指定图片/SVG 基准目录、`setFontSize()`、`setTextColor()`；
5. 可选：调用 `setMarkdown()` 动态更新文档（例如加载另一份 `.md` 文件）。

## 6. 验证

在 QEMU 中运行后应看到：

- 标题、引用、表格、列表、任务列表、代码块、链接、强调样式全部渲染；
- 内联数学公式（`E=mc^2`、分数、根号）与显示公式（积分、求和、矩阵、极限、缩放括号）正确排版；
- `ewok.png` 图片居中显示，`flowchart.svg` 流程图显示渐变框、箭头与
  `MARKDOWN → PARSE → LAYOUT → RENDER` 文字，内联 ```` ```svg ```` 徽章正常；
- 拖拽、滚动条拖动可浏览全文，底部 `Final notes` 完整可见。
