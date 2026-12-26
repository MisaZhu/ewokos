# EWUI Kit Demo —— Widget++ Kit 控件展示

`ewuiKitDemo` 是 Widget++ 的 **EWUI Kit 组件**（Tailwind CSS 风格）展示应用，
对应 <https://gpui-kit.com/zh-CN/component/> 组件目录中的全部新增控件。
应用本身完全使用 EWUI 风格 Element 构建器 + Tailwind 工具类编写，左侧是 Kit
`Sidebar` 分类导航，右侧是可滚动（`ScrollView`）的卡片画廊。

## 1. 运行

```sh
# 编译
make -C porting.qemu/system ARCH=aarch64 x -j8

# 启动 X 桌面后在 xapps 里打开 "EWUI Kit"
# 或在 xterm 中直接运行
/apps/ewuiKitDemo/ewuiKitDemo
```

## 2. 界面结构

```
┌──────────────────────────────────────────────────────────────┐
│ root: flex row p-4 gap-4 bg-slate-100                        │
│ ┌───────────────┐  ┌───────────────────────────────────────┐ │
│ │ Sidebar 卡片   │  │ ScrollView（右侧可滚动）              │ │
│ │  EWUI Kit     │  │  ┌─ 卡片: 组件标题 h-5 ───────────┐   │ │
│ │  Basics       │  │  │  flex row gap-3 预览内容       │   │ │
│ │  Forms        │  │  └────────────────────────────────┘   │ │
│ │  Layout       │  │  ┌─ 下一张卡片 ...                   │ │
│ │  Advanced     │  │                                       │ │
│ │ 59 components │  │  （内容超出时右侧出现滚动条）         │ │
│ └───────────────┘  └───────────────────────────────────────┘ │
└──────────────────────────────────────────────────────────────┘
```

页面切换由 `Sidebar::setOnChange` 驱动：`showPage()` 先调用
`scroll->clearContent()`，然后重新构建当前分类的卡片列，并设置内容总高度。

## 3. 四个分类页面

### Basics（基础组件）

| 卡片 | 控件 |
| --- | --- |
| Badge · Tag · Kbd | `Badge`（含圆点徽章）、`Tag`（可关闭）、`Kbd` |
| Icon | `Icon` 与 40 个内置矢量图标中的一组（Home、User、Settings、Search、Bell、Calendar、Mail、Lock、Star、Heart、Folder、File、Trash、Edit、Plus、Check、Close、Info） |
| Alert | `Alert` 的 Info / Success / Warning / Error 四种变体，Error 带可关闭按钮 |
| Spinner · Skeleton · Shimmer · Empty | 动画与占位组件 |
| Marker · Bubble · Attachment · Clipboard | 章节标记、左右聊天气泡、附件卡片、复制按钮 |
| GroupBox · DescriptionList | 带标题的分组框（内部放一个 `Label`）与键值对列表 |
| DiffView | 上下文 / 新增 / 删除行着色 |
| Rating · Stepper · StatusBar | 星级评分（可点击）、步骤条、三段状态栏 |

### Forms（表单组件）

| 卡片 | 控件 |
| --- | --- |
| Textarea · InputGroup | 多行输入框；带 `$` 前缀和 `.com` 后缀的 `InputGroup` |
| Select · Combobox · DatePicker · TimeField | 下拉选择、可搜索下拉、日期选择器、时间字段 |
| Calendar | 月份切换 + 日期选择 `Calendar` |
| ColorPicker | 12 色调色板，点击切换选中色 |
| SpeechButton | 点击切换录音状态并计时 |
| Form · FormItem | 包含 Email `InputGroup` 和 Plan `Select` 的表单 |
| Settings | 开关 / 数值 / 跳转三种设置行 |
| Questionnaire | 两步问卷，选择后自动推进到下一题 |

### Layout（布局组件）

| 卡片 | 控件 |
| --- | --- |
| ItemList · VirtualList | 普通列表（选中项高亮 + 滚轮滚动）与 60 行虚拟滚动列表 |
| Table · DataTable | 可排序数据表（点击表头升降序、点击行选中） |
| TreeView | 可展开 / 折叠的树形列表 |
| Dock | 标签页容器（Overview / Details / Activity） |
| GridLayout | 3 列网格布局，6 个彩色单元 |
| Carousel | 3 页轮播，箭头 + 圆点 + `onChange` |
| Resizable | 左右可拖动分隔条的双面板容器（初始 40% / 60%） |
| Chart · Plot | 柱状图（每周下载量）与折线坐标图（温度） |

### Advanced（高级组件）

| 卡片 | 控件 |
| --- | --- |
| Message · MessageScroller | 单条消息气泡与可滚动多消息会话 |
| Notification | Success / Error 通知卡片 |
| MenuList · DropdownButton · Popover · HoverCard · Tooltip | 菜单列表、下拉按钮（弹出菜单浮层）、浮层卡片、悬浮卡片、气泡提示 |
| CommandPalette · ThemeSwitcher · FocusTrap | 命令面板、主题切换开关、Tab 键焦点循环容器 |
| Dialog · AlertDialog · Sheet | 三个按钮分别打开 `DialogBox`、`AlertDialogBox`、`Sheet` 模态浮层 |
| Editor | 只读代码编辑器（行号、语法着色、滚动条） |

## 4. 关键交互说明

- **滚动**：`ScrollView` 支持鼠标滚轮、在空白 / 卡片间隙按住拖动、拖动右侧滚动条滑块或点击轨道；
- **Select / Combobox / DropdownButton**：点击后在 `RootWidget` 上显示 `ChoicePopup`
  浮层；`Combobox` 支持在浮层内输入过滤、上下键切换、回车确认；点击浮层外区域自动关闭；
- **DatePicker**：点击弹出 `Calendar` 浮层，选择日期后回填并触发 `onChange`；
- **Table / DataTable**：点击表头按列排序（`DataTable` 每次升序，`Table` 切换升降序）；
- **Carousel / Dock**：点击箭头、圆点或标签切换页面，触发 `onChange`；
- **Resizable**：按住中间分隔条左右拖动，比例限制在 10%–90%；
- **CommandPalette**：点击搜索框获取焦点后输入过滤，上下键移动高亮，回车执行；
- **DialogBox / AlertDialogBox / Sheet**：打开时带全窗口半透明遮罩，点击确认 / 取消 /
  背景或按 Esc 关闭并触发对应回调；
- **ThemeSwitcher**：切换 `RootWidget::setStyleTheme()` 的深色状态并触发 `onChange`。

## 5. 在自己的应用中使用 Kit 组件

```cpp
#include <Widget/Ewui.h>
#include <Widget/Kit.h>
#include <Widget/ScrollView.h>
using namespace Ewok;

/* Tailwind 风格布局 + Kit 控件 */
Element view = root().flex().flex_col().p_4().gap_3().size_full().bg("slate-100");

Element col = div().flex().flex_col().gap_3().flex_1().w_full();
col.child(label("Settings").h_5().text_left().text_sm().font_semibold().text_color("slate-800"));

Settings* st = new Settings();
st->addRow(SettingsRow("Dark mode", "Use dark colors", 0, true));
st->addRow(SettingsRow("Language", "Display language", 1, false, "English"));
st->setClass("w-full h-[112px]");
col.child(Element(st));

view.child(col);
win.setRoot(static_cast<RootWidget*>(view.release()));
```

如果要像本应用一样做可滚动页面，使用 `ScrollView`：

```cpp
ScrollView* scroll = new ScrollView();
Element scrollEl(scroll);
scrollEl.flex_1().h_full();
view.child(scrollEl);

Element content = div().flex().flex_col().gap_3().p_4().w_full();
content.child(card1);               // 卡片组件
scroll->clearContent();             // 切换页面前清空旧内容
scroll->setContent(content.release());
scroll->setContentHeight(16 + 16 + cardH1 + 12);  // 上下 padding + 卡片高度和 + 间距
```

模态组件（`DialogBox` / `AlertDialogBox` / `Sheet`）通过 `open(rootWidget)` 显示，
内部会把自己挂到 `RootWidget` 的 overlay 层上，关闭或析构时自动移除。

## 6. 添加一个新页面 / 新卡片

1. 在 `ewuiKitDemo.cc` 中新增 `buildXxx(GalleryPage& pg)` 函数；
2. 使用 `pg.add("卡片标题", body, bodyHeight)` 添加卡片：`cardBox()` 会自动生成
   标题（`h-5 text-sm font-semibold text-slate-800`）和 `flex row gap-3` 的内容区，
   并按 `bodyHeight + 60` 计算卡片高度；
3. `showPage()` 中把新页面接进 `switch(idx)`；
4. 保持 `GalleryPage::height` 的累加公式 `16 + Σ(bodyH + 60) + 12*(n-1) + 16`
   与 Tailwind 的 `p-4` / `gap-3` 一致，确保滚动范围正确。

`body` 可以是任意 `Element`：多控件横排直接用 `sized(widget, w, h)` 包裹固定尺寸，
单控件铺满卡片时直接传入即可，纵向多个控件用
`div().flex().flex_col().gap_2().w_full().h_full()` 等分高度。

## 7. 示例说明与限制

本应用是控件展示与 API 演示，部分交互做了合理简化：

- `SpeechButton` 仅演示按住 / 点击后的录制状态与计时，不访问音频输入；
- `Editor` 为只读语法着色视图，不支持文本编辑；
- `Chart` / `Plot` 为静态数据可视化，不支持缩放和交互式数据点；
- `CommandPalette` 的回调（`setOnRun`）只提供被选中命令的序号，由使用者自行执行动作；
- 下拉浮层（`Select` / `Combobox` / `DropdownButton`）的控制器按控件实例缓存在静态
  容器中，与控件同生命周期（应用常驻场景无需释放）。

完整组件 API、配色与绘制约定见
[`system/xwin/libs/widget++/README.md`](../../../libs/widget++/README.md)
以及 `system/xwin/libs/widget++/include/Widget/Kit.h`。
