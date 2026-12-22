# EwokOS Native Shell 性能瓶颈深度分析

结合上一次 Gaokun3 真机性能测试，以及这次对 QuickJS、TSX Runtime、Taffy、Widget++、libx 和 xserverd 源码的审查，我认为：

**目前 NSH 最大的架构问题是一次很小的状态变化，仍然会触发大量与该变化无关的计算。**

虽然新版 `nsh-xwin` 已经实现控件复用、批量提交和 Dirty Rect，但增量更新尚未覆盖整个渲染链路，尤其是 JS 组件执行、布局计算和系统窗口合成。

如果目标是让 EwokOS 上的 NSH 达到接近原生 C++ 应用的流畅度，需要进一步优化整个 UI 运行时。

---

# 一、目前性能到底差在哪里

## 1. Gaokun3 真机测试结果

根据之前完成的 1,440 次真机交互测试：

| 性能指标 | 原版 nsh | 新版 nsh-xwin | 理想目标 |
|---|---:|---:|---:|
| xprocs 交互帧率 | 6.42 FPS | 10.93 FPS | 60 FPS |
| Gallery 交互帧率 | 5.53 FPS | 6.05 FPS | 60 FPS |
| xprocs 交互延迟 | 147.7 ms | 91.1 ms | < 33 ms |
| Gallery 交互延迟 | 171.8 ms | 156.8 ms | < 33 ms |
| xprocs 堆内存 | 31.18 MiB | 33.05 MiB | < 20 MiB |
| Gallery 堆内存 | 106.70 MiB | 110.89 MiB | < 50 MiB |
| Gallery 启动耗时 | 14.83 s | 14.57 s | < 2 s |

理想目标是建议的工程指标，尚未验证可达性。

## 2. 最值得关注的现象

Gallery Switch 示例已经实现：

- 408 个控件中复用 396 个。
- 每帧跨层调用从 2,116 次减少到 8 次。
- 实际重绘像素减少约 93.46%。
- 交互帧率却只提升了 9.4%。

这说明一个重要问题：

**即便绝大部分控件不需要重新绘制，NSH 仍然花费大量时间重新计算整个界面。**

## 3. 当前一帧时间花在哪里

根据真机记录，可以把交互粗略分为应用处理和窗口提交确认两个阶段。

| 应用 | 应用处理 P50 | 提交确认 P50 | 两者差值 |
|---|---:|---:|---:|
| 原版 xprocs | 89.9 ms | 147.7 ms | 57.8 ms |
| 新版 xprocs | 60.6 ms | 91.1 ms | 30.5 ms |
| 原版 Gallery | 122.5 ms | 171.8 ms | 49.3 ms |
| 新版 Gallery | 107.1 ms | 156.8 ms | 49.7 ms |

新版 Gallery 大致表现为：

```text
应用事件处理、JS、布局、绘制、提交
████████████████████████████████ 107 ms

等待窗口提交确认
███████████████                   50 ms

60 FPS 单帧预算
█████                             16.67 ms
```

这里的差值是两个中位数之间的差，仅用于判断量级，不能直接当作 GPU 执行时间。

即使将窗口提交等待完全消除，Gallery 的应用处理本身也需要约 107ms，距离 60 FPS 的预算仍然有超过六倍的差距。

因此，**应用运行时应该放在 GPU 优化之前重点处理。**

---

# 二、当前 NSH 渲染架构

目前的架构可以简化为：

```mermaid
flowchart TD
    A[鼠标 / 键盘 / 定时器] --> B[Signal 状态变化]
    B --> C[QuickJS 重新执行 TSX 组件]
    C --> D[构造完整 JS 节点树]
    D --> E[样式解析与文字测量]
    E --> F[比较布局参数]
    F --> G[Taffy 布局计算]
    G --> H[生成完整绘制描述]
    H --> I[比较新旧 Widget]
    I --> J[增量提交 Widget++]
    J --> K[Dirty Rect 局部绘制]
    K --> L[libx 画布复制]
    L --> M[xserverd 窗口合成]
    M --> N[G2D / Framebuffer]

    style C fill:#ef6666,color:#fff
    style D fill:#ef6666,color:#fff
    style E fill:#ef6666,color:#fff
    style G fill:#ed9b42,color:#fff
    style H fill:#ef6666,color:#fff
    style J fill:#35a875,color:#fff
    style K fill:#35a875,color:#fff
    style L fill:#ed9b42,color:#fff
    style M fill:#ed9b42,color:#fff
```

绿色部分已经具备增量处理能力。

红色部分仍有较多全量计算。

橙色部分存在缓存、复制或合成方面的进一步优化空间。

---

# 三、第一大瓶颈：QuickJS 全组件重新执行

**优化优先级：P0**

这是我认为目前最值得投入的方向。

## 当前实现

源码：[runtime.js](system/xwin/apps/nsh/res/runtime.js#L747)

每次执行渲染时，运行时都会进行类似操作：

```javascript
nodes = [];

visit(root, -1, w);

layout(w, h, previous, 0);
```

而在 `visit()` 内部：

```javascript
if (typeof type === "function") {
    return run(type, props,
        () => visit(type(props), parent, available));
}
```

这意味着组件函数仍然会重新执行。

假设界面是这样的：

```text
Gallery
 ├── Sidebar
 │    ├── 75 个示例入口
 │    ├── 分组
 │    └── 图标
 ├── Toolbar
 └── Content
      ├── Title
      ├── Description
      └── Switch
```

用户只是点击了一次 Switch。

当前仍然需要重新遍历：

```text
Gallery
Sidebar
Toolbar
Content
Title
Description
Switch
```

然后生成新的节点描述，最后再发现其中 396 个控件没有变化。

这会消耗大量 QuickJS 解释执行时间。

## 应该如何优化

建议实现真正的细粒度响应式组件系统，采用类似 SolidJS 的依赖跟踪思路。

```mermaid
flowchart LR
    A[notifications Signal] --> B[Switch]
    A --> C[状态文字]
    D[theme Signal] --> E[主题相关组件]
    F[search Signal] --> G[搜索结果]
    H[process Signal] --> I[进程列表]
```

每个 Signal 只通知订阅它的组件。

例如：

```tsx
const enabled = signal(false);

<Switch checked={enabled()} />

<Text>
  {enabled() ? "开启" : "关闭"}
</Text>
```

当 `enabled` 改变时，只需要更新：

- Switch 的 checked 属性。
- Text 的内容。
- 必要的局部布局。
- 对应的损伤区域。

其他组件保持原来的对象、布局和绘制结果。

### 当前与目标

| 项目 | 当前实现 | 优化后 |
|---|---|---|
| 组件函数 | 每帧重新遍历执行 | 依赖变化时执行 |
| 节点树 | 每帧重新构建 | 持久化 |
| Signal | 触发窗口更新 | 通知具体订阅者 |
| 属性比较 | 全树比较 | 变化属性比较 |
| 复杂度 | 接近 O(N) | 理想情况下接近 O(K) |

N 是全部节点数量，K 是受影响节点及必要关联节点数量。

另外，当前 [runtime.js 第 101 行](system/xwin/apps/nsh/res/runtime.js#L101) 中，组件重放时还会将对应的 `computed` 标记为 dirty，这也削弱了计算结果缓存的作用。

---

# 四、第二大瓶颈：Taffy 布局引擎没有真正增量化

**优化优先级：P0**

当前 Taffy 已有布局结果缓存，但缓存粒度较大。

## 当前的问题

源码：

- [runtime.js](system/xwin/apps/nsh/res/runtime.js#L686)
- [bridge.c](system/xwin/apps/nsh/bridge.c#L144)
- [rust/ffi.rs](system/xwin/apps/nsh/rust/ffi.rs#L251)

目前逻辑大致为：

```javascript
const boxes =
    old && sameRows(rows, old.rows)
        ? old.boxes
        : nativeLayout(w, h, rows);
```

所有布局参数完全相同时，可以复用旧布局。

只要有部分参数变化，就可能重新提交整棵树。

进入 Rust 之后：

```rust
unsafe extern "C" fn layout_reset() {
    unsafe {
        SCENE = None;
    }
}
```

旧的布局场景被直接释放。

然后重新：

- 创建 Taffy 节点。
- 设置所有节点样式。
- 重建父子关系。
- 执行布局。
- 导出全部布局坐标。

一个节点包含 29 个布局输入字段。以 Gallery 的 408 个控件计算，一次完整布局需要处理约 11,832 个输入字段。

即使 JS 到 C++ 的接口调用只有一次，内部仍然需要读取和转换大量数据。

## 建议方案

将 Taffy Tree 作为每个窗口的长期对象保存。

```text
Window
 └── Persistent Taffy Tree
      ├── Node 1
      ├── Node 2
      ├── Node 3
      └── Node 408
```

仅更新发生变化的节点。

同时将失效类型细分：

| 变化类型 | 是否需要重新布局 | 是否需要重新绘制 |
|---|---|---|
| 背景颜色 | 否 | 是 |
| 文字颜色 | 否 | 是 |
| Switch 开关状态 | 通常否 | 是 |
| 固定尺寸文本内容 | 视换行情况 | 是 |
| 宽度、高度 | 是 | 是 |
| 插入、删除组件 | 是 | 是 |
| 滚动位置 | 通常否 | 是 |
| 平移、透明度动画 | 通常否 | 可仅合成 |

这样可以充分利用 Taffy 的布局缓存，并由受影响的父子关系决定重新计算范围。

---

# 五、第三大瓶颈：生产环境可能存在重复重绘

**优化优先级：P0，建议最先修复**

这是本次源码审查发现的一个重要问题。

源码：[main.c 第 183 行](system/xwin/apps/nsh/main.c#L183)

```c
else if (changed) {
    desktop_refresh();
    xwin_repaint(win);
}
```

发生输入变化时，当前窗口立即重绘，同时设置全局刷新标志。

接下来进入事件循环：

```c
desktop_pump(false);
usleep(16000);
```

而 [desktop.c 第 136 行](system/xwin/apps/nsh/desktop.c#L136)：

```c
if(dirty && !shutdown)
    for(int i=0; i<MAX_WINDOWS; i++) {
        xwin_t *win = surfaces[i].win;

        if(win && win->xinfo && win->xinfo->visible)
            xwin_repaint(win);
    }
```

这意味着一次点击可能导致：

```text
点击按钮
    ↓
立即重绘当前窗口
    ↓
设置全局刷新
    ↓
进入空闲事件循环
    ↓
再次重绘当前窗口
    ↓
同时重绘其他可见窗口
```

即便第二次没有像素发生变化，JS 仍然可能重新遍历整个组件树。

而之前的性能测试程序在一次事件循环内连续派发测试点击，没有完整覆盖每次真实输入之后的空闲补画过程。

所以，真实使用时可能存在额外开销。

## 优化方案

引入统一帧调度器 Frame Scheduler。

```text
鼠标事件 ─────┐
键盘事件 ─────┤
Signal 更新 ──┼──→ 标记 Dirty
定时器 ───────┤         ↓
动画更新 ─────┘     合并更新请求
                       ↓
                  下一帧统一提交
```

需要实现：

- 每个窗口独立的 Dirty 标记。
- 同一帧多次状态变化合并。
- 已完成绘制的窗口不重复提交。
- 关联弹窗按实际依赖刷新。
- 无变化时跳过整个渲染过程。
- 保留必须执行的布局后续更新。

这项改动范围相对较小，值得优先验证。

---

# 六、第四大瓶颈：Dirty Rect 没有贯穿整个图形系统

**优化优先级：P0**

当前 Widget++ 已经能够局部绘制，但后面的窗口提交和合成仍然存在全量操作。

## 1. libx 仍然复制完整画布

源码：[libx/xwin.c](system/xwin/libs/x/src/xwin.c#L457)

异步提交路径仍然通过完整尺寸的 `graph_blt` 将工作画布复制到提交缓冲区。

Gallery 窗口为 1080 × 850，采用 32 位像素：

```text
1080 × 850 × 4 = 3,672,000 Bytes
```

每次完整复制约 3.50 MiB。

如果达到 60 FPS：

| 项目 | 数据量 |
|---|---:|
| 单帧完整画布 | 3.50 MiB |
| 每秒复制数据 | 210 MiB |
| 读取加写入的理论流量 | 420 MiB/s |

但一个 Switch 的实际损伤面积仅为 60,038 像素，约 235 KiB。

应用端已经减少了大部分绘制，提交端仍然可能复制完整画布。

## 2. xserverd 的局部合成存在限制

源码：[xrender.c 第 614 行](system/xwin/drivers/xserverd/xrender.c#L614)

目前局部合成路径需要同时满足多项条件，其中包括：

```c
win->xinfo->alpha
win->xinfo->ws_damage_valid
win->shadow_valid
!win_bg_effect_active(x, win)
```

而 NSH 主窗口使用普通窗口创建方式，默认没有开启 alpha。

因此，按照当前默认代码路径，普通 NSH 主窗口无法进入这条特定的局部合成优化路径。

**这也解释了为什么应用端的 Dirty Rect 收益没有完全传递到窗口系统。**

具体影响比例还需要通过 xserverd 运行时计数器确认。

## 建议实现端到端 Dirty Rect

```mermaid
flowchart LR
    A[组件变化] --> B[Widget Dirty Rect]
    B --> C[libx 局部复制]
    C --> D[xserverd 局部合成]
    D --> E[G2D 局部加速]
    E --> F[Framebuffer 更新]

    style A fill:#35a875,color:#fff
    style B fill:#35a875,color:#fff
    style C fill:#ed9b42,color:#fff
    style D fill:#ed9b42,color:#fff
    style E fill:#ed9b42,color:#fff
```

重点包括：

- libx 支持多损伤矩形复制。
- 不透明窗口支持局部合成。
- 使用缓冲区版本号保证未更新区域正确。
- 累积尚未提交的损伤区域。
- 窗口缩放、遮挡恢复等情况下回退完整刷新。
- 大面积复制交给 G2D，小面积复制根据实测决定是否使用 CPU。

双缓冲需要特别注意历史像素一致性，否则容易出现残影、内容回退和撕裂。

---

# 七、第五大瓶颈：JS 与 C++ 数据转换仍然昂贵

**优化优先级：P1**

目前虽然跨层调用次数大幅降低，但调用内部的数据处理成本仍然存在。

现在大致是：

```text
JS Array
    ↓
JS Object
    ↓
JS_GetPropertyUint32
    ↓
JS_ToInt32 / JS_ToFloat64
    ↓
C++ Widget
```

每次生成一批对象，再由原生代码逐字段提取。

当前运行时还会生成类似结构：

```javascript
{
    rects: [],
    lines: [],
    icon: [],
    offset: 0
}
```

这种方式开发方便，但会产生大量临时对象和属性访问。

## 推荐方案：二进制 Command Buffer

使用 QuickJS 的 `ArrayBuffer`、`TypedArray` 配合 C++ 固定格式命令。

```text
┌──────────────────────────────┐
│ Command Buffer               │
├──────────────────────────────┤
│ UPDATE_TEXT     id=103       │
│ SET_COLOR       id=106       │
│ SET_CHECKED     id=208       │
│ INVALIDATE      x,y,w,h      │
│ PRESENT                      │
└──────────────────────────────┘
```

JS 侧只写入变化的属性，C++ 直接解析连续内存。

| 当前方式 | 推荐方式 |
|---|---|
| JS 嵌套数组 | TypedArray |
| 动态对象属性 | 固定字段 |
| 每帧生成大量临时对象 | 复用命令缓冲区 |
| 逐字段转换 | 批量读取 |
| 每帧扫描完整控件槽位 | 提交变化控件 ID |

这项优化应该与细粒度组件更新同时推进，避免只是将全量对象转换成全量二进制数据。

---

# 八、第六大瓶颈：TSX 启动时现场编译

**优化优先级：P0，主要影响启动速度和内存**

这是 Gallery 启动需要十几秒的重要候选原因。

源码：

- [bridge.c 第 333 行](system/xwin/apps/nsh/bridge.c#L333)
- [runtime.js 第 219 行](system/xwin/apps/nsh/res/runtime.js#L219)

当前启动过程：

```text
加载 QuickJS
    ↓
加载 compiler.js
    ↓
加载 API、标准库、媒体等框架模块
    ↓
读取 TSX 文件
    ↓
Sucrase 转译 TypeScript 和 JSX
    ↓
new Function 编译 JavaScript
    ↓
解析依赖模块
    ↓
执行应用
    ↓
首次布局和绘制
```

这相当于用户每次打开应用时，都要在 EwokOS 上执行部分编译工作。

### 还有一个 Gallery 特有的问题

在 QEMU Switch 示例的加载日志中，本次审查发现：

- 加载了 66 个文件。
- 对应源码及资源约 1.35 MB。
- TS/TSX 源码约 715 KB。
- 进入 Switch 前先加载了 Stocks 和它的 7 个子模块。
- 随后再加载约 162 KB 的 `Controls.tsx`。

原因是 Gallery 初始选择 Stocks，在窗口尺寸确定后才异步切换到指定示例。

这会带来额外启动开销。

## 推荐方案：构建时预编译

```mermaid
flowchart LR
    A[App.tsx] --> B[构建机 TSX 转译]
    B --> C[JavaScript]
    C --> D[QuickJS 字节码编译]
    D --> E[App.qbc]
    E --> F[EwokOS QuickJS 加载执行]
```

保留两种模式：

| 功能 | 开发模式 | 发布模式 |
|---|---|---|
| TSX 直接运行 | 支持 | 可选回退 |
| 在线转译 | 支持 | 默认关闭 |
| QuickJS 字节码 | 可选 | 默认开启 |
| 模块依赖 | 动态解析 | 构建时整理 |
| 调试信息 | 完整 | 精简 |
| 热更新 | 支持 | 按需开启 |

字节码需要与目标 QuickJS 版本、构建配置和架构保持兼容，并仅加载可信构建产物。

此外，Shader、Video、WebView、Terminal 等模块应该按需加载。

xprocs 这样的普通系统应用，没有必要在启动时初始化全部复杂媒体功能。

---

# 九、第七大瓶颈：内存分配与垃圾回收

**优化优先级：P1**

当前真机测量：

| 应用 | 堆内存峰值 |
|---|---:|
| 原版 xprocs | 31.18 MiB |
| 新版 xprocs | 33.05 MiB |
| 原版 Gallery | 106.70 MiB |
| 新版 Gallery | 110.89 MiB |

新版保留控件记录后，内存进一步增加。

从代码看，内存压力可能来自：

- TSX 编译器和源码。
- QuickJS 模块缓存。
- 持久化组件对象。
- 新旧节点描述。
- 布局参数数组。
- 绘制命令数组。
- 字符串和闭包。
- Widget++ 原生对象。
- Taffy 布局树的反复创建与释放。

当前没有独立的 QuickJS 堆、原生堆和 GC 暂停时间测量，因此还不能确定每一项的占比。

## 优化方向

### 1. 对象复用

采用长期保存的节点对象：

```text
NodePool
StylePool
LayoutPool
PaintCommandPool
TextCache
```

避免每帧重新创建相同结构。

### 2. 按需加载模块

未使用的模块不进入运行时。

### 3. 字体与文字缓存

当前已有文字测量缓存，但 [runtime.js 第 384 行](system/xwin/apps/nsh/res/runtime.js#L384) 中缓存超过 4096 条后会整体清空。

可以进一步改为：

- LRU 文字测量缓存。
- 文字换行结果缓存。
- 字形缓存。
- 静态图标缓存。
- 重复文字的绘制结果缓存。

### 4. 记录 GC 和分配统计

需要真实统计：

- 每帧新分配对象数量。
- 每帧分配字节数。
- QuickJS GC 次数和耗时。
- JS 活跃对象内存。
- 原生 Widget 内存。
- 缓存实际命中率。

---

# 十、第八大瓶颈：应用本身存在重复计算

以新版 xprocs 为例。

源码：[App.tsx](system/xwin/apps/xprocs/res/App.tsx#L108)

当前组件执行时会进行：

```javascript
const rows = procs.filter(...);

rows.sort(...);

const picked = rows.find(...);
```

还会计算历史数据、布局尺寸以及曲线绘制参数。

即使用户只是打开详情、切换选中状态，也可能重新执行这些逻辑。

建议采用：

| 数据 | 优化方式 |
|---|---|
| 进程列表 | 快照缓存 |
| PID 排序 | 缓存排序索引 |
| 正序和倒序切换 | 复用已有排序结果反转 |
| 搜索 | 查询条件变化时计算 |
| CPU 曲线 | 新采样到达时更新 |
| 内存曲线 | 复用历史绘制结果 |
| 表格行 | 稳定控件 ID |
| 进程详情 | 独立组件更新 |
| 静态标题与图标 | 静态图层缓存 |

现有 NSH 已经具备部分列表虚拟化机制，应进一步保证可见行以外的数据不参与无关计算。

---

# 十一、我建议的下一代 NSH 架构

从 EwokOS 长期发展来看，我建议让 NSH 演进成一个以 TSX 描述界面、原生运行时负责布局和绘制的框架。

```mermaid
flowchart TD
    A[TSX Application] --> B[Build-time Compiler]
    B --> C[QuickJS Bytecode]

    C --> D[Reactive Runtime]

    D --> E[Signal Dependency Graph]
    E --> F[Dirty Component Queue]

    F --> G[Persistent Native UI Tree]

    G --> H[Incremental Taffy Layout]
    G --> I[Widget++ Native Controls]
    G --> J[Cached Display List]

    H --> K[Frame Scheduler]
    I --> K
    J --> K

    K --> L[Damage Region]
    L --> M[libx Partial Present]
    M --> N[xserverd Compositor]

    N --> O[CPU Rendering]
    N --> P[GPU G2D]
    N --> Q[GPU Shader]

    O --> R[Display]
    P --> R
    Q --> R

    style D fill:#367bd6,color:#fff
    style G fill:#367bd6,color:#fff
    style K fill:#35a875,color:#fff
    style N fill:#35a875,color:#fff
```

### 各层职责

| 层级 | 技术 | 职责 |
|---|---|---|
| 应用层 | TSX | 界面与业务逻辑 |
| 编译层 | 构建时转译 | JSX、TypeScript、字节码 |
| 脚本层 | QuickJS | 状态管理和事件响应 |
| 响应式层 | Signal Graph | 精确定位更新对象 |
| 控件层 | Widget++ | 持久化原生控件 |
| 布局层 | Rust Taffy | 增量布局 |
| 绘制层 | Graph / Display List | 绘制缓存、局部刷新 |
| 窗口层 | libx | 缓冲区与损伤提交 |
| 合成层 | xserverd | 窗口合成与 GPU 加速 |

这样既能保留 TSX 的开发效率，也能充分利用 EwokOS 已有的 C++ 控件和图形系统。

---

# 十二、是否需要更换 QuickJS？

我的建议是**暂时保留 QuickJS**。

| 引擎 | 优势 | 对 EwokOS 的代价 |
|---|---|---|
| QuickJS | 轻量、易嵌入、支持字节码 | 解释执行速度有限 |
| V8 | 高性能 JIT、成熟生态 | 移植复杂、内存和系统依赖较多 |
| JavaScriptCore | 高性能执行引擎 | 构建与平台适配复杂 |
| Hermes | 面向应用场景、支持预编译 | 需要引入新的运行时和工具链 |
| TSX 静态编译为原生代码 | 有较高性能潜力 | 编译器开发和动态语义兼容成本很高 |

当前最大的性能收益很可能来自减少每帧需要执行的 JS 工作量。

一次 Switch 变化如果只需要修改几个属性，QuickJS 可能已经足够。只有经过细粒度更新后，仍然测得 JS 执行占据主要时间，才值得考虑替换引擎。

---

# 十三、具体优化路线

建议分五个阶段实施。

| 阶段 | 优化内容 | 优先级 | 主要收益 |
|---|---|---|---|
| 第一阶段 | 性能埋点、消除重复重绘、统一帧调度 | P0 | 降低无效计算 |
| 第二阶段 | Signal 细粒度更新、持久化组件树 | P0 | 提升交互帧率 |
| 第三阶段 | Taffy 增量布局、二进制命令缓冲 | P0 | 降低 CPU 消耗 |
| 第四阶段 | libx 局部复制、xserverd 局部合成、G2D | P0 | 降低提交延迟 |
| 第五阶段 | 字节码预编译、模块懒加载、内存优化 | P1 | 提升启动速度 |

## 60 FPS 的建议时间预算

| 阶段 | 单帧目标 |
|---|---:|
| 事件处理 | 0.5 ms |
| QuickJS 响应式更新 | 2.0 ms |
| Taffy 增量布局 | 1.5 ms |
| Widget 属性更新 | 1.0 ms |
| 文字与图形绘制 | 3.0 ms |
| libx 提交 | 1.0 ms |
| xserverd 合成 | 3.0 ms |
| 显示及调度余量 | 4.67 ms |
| **总计** | **16.67 ms** |

这是目标预算，需要通过分阶段实测调整。

---

# 十四、下一步必须建立性能分析工具

我建议给 EwokOS 开发一个原生的 `nsh-profiler`，在应用运行时提供类似开发者工具的性能面板。

例如以下示意界面：

```text
┌──────────────────────────────────────────────┐
│ NSH Performance Monitor            xprocs   │
├──────────────────────────────────────────────┤
│ FPS       58.7       Frame      17.03 ms    │
│ CPU       24.3%      Heap       18.6 MiB    │
├──────────────────────────────────────────────┤
│ Frame Breakdown                              │
│                                              │
│ JS Runtime     ████████           2.31 ms    │
│ Layout         ███                0.82 ms    │
│ Widget Update  ██                 0.53 ms    │
│ Paint          █████████          2.87 ms    │
│ Present        ███                0.91 ms    │
│ Compositor     ███████████        3.42 ms    │
├──────────────────────────────────────────────┤
│ Components        408                        │
│ Updated            12                        │
│ Reused            396                        │
│ Layout Nodes        4                        │
│ Dirty Area       6.54%                       │
│ JS Allocations     28                        │
│ GPU Blits           3                        │
│ Redundant Paints    0                        │
└──────────────────────────────────────────────┘
```

以上数值仅为界面设计示意。

性能分析工具需要覆盖：

- 各组件的执行时间。
- Signal 依赖和更新次数。
- Taffy 缓存命中率。
- JS 与原生数据传输量。
- Dirty Rect 面积。
- 实际复制字节数。
- G2D 使用次数与耗时。
- xserverd 合成时间。
- 每次输入触发的重绘次数。
- P50、P95、P99 帧时间。

后续真机测试还需要加入固定输入频率、真实鼠标键盘事件、连续滚动、窗口缩放和多窗口场景，避免仅凭满负荷连续点击判断 CPU 效率。

---

# 最终建议

我认为 EwokOS 的 NSH 最值得发展的方向是：

**TSX + QuickJS + 细粒度响应式更新 + 持久化 Widget++ + 增量 Taffy + GPU 合成。**

下一轮开发最优先处理四件事：

1. **消除重复重绘，建立统一帧调度器。**
2. **实现 Signal 驱动的组件级增量更新，彻底减少全树重放。**
3. **持久化 Taffy 布局树，实现真正的增量布局。**
4. **打通 Widget++、libx、xserverd 的端到端 Dirty Rect。**

这四项完成后，再根据真机分阶段性能数据决定 GPU 加速、字节码和执行引擎的后续投入。

本次为源码分析与已有真机数据复核，没有修改代码，也没有重新运行真机性能测试。具体到 QuickJS、Taffy、GC 和 GPU 各自的耗时占比，仍需通过独立埋点确认。
