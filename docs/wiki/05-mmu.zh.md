# 05 内存管理与 MMU

> 语言: [English](05-mmu.md) | **中文**
>
> 本章目标：理解虚拟内存与页表，看懂 EwokOS 如何建立内核内存布局，
> 理解物理页分配器（kalloc）与内核堆（kmalloc），
> 以及为什么每个进程都以为自己独占了整个内存。
> 本章对应实验主线的"第 3 套代码"：系上安全带，从物理世界进入虚拟世界。
> 本章术语（MMU/VA/PA/PTE/TLB/TTBR/CoW…）见 [附录·术语表](99-glossary.zh.md)。

这是操作系统最核心、也最精妙的一章。请慢慢读。

## 5.1 问题：内存不够分，还不能乱分

树莓派 3B 只有 1GB 内存。上面要跑内核、文件系统、窗口系统、十几个应用。
三个问题必须解决：

1. **隔离**：进程 A 不能读写进程 B 的内存，更不能碰内核内存；
2. **欺骗**：每个进程都以为"内存从 0 开始、全是我的"，编写程序不用关心别人；
3. **灵活**：程序使用的内存不必物理连续，还能按需增长。

解决方案就是 **MMU（内存管理单元）** + **虚拟内存**。

## 5.2 虚拟地址的意义

先不谈实现，问一个更根本的问题：**为什么不直接用物理地址？**

想象没有虚拟地址的世界。你写一个程序，链接器得给它指定一个物理地址段，
比如 `0x100000`。问题是：

- **撞车**：另一个程序也想要 `0x100000` 怎么办？谁先加载谁占？
  冲突了就得搬家——可代码里所有绝对地址都要跟着改；
- **暴露**：程序拿着物理地址，就能读写任何地方，包括内核、
  别的进程、硬件寄存器。安全无从谈起；
- **碎片**：程序要 10MB 连续内存，可物理内存里东一块西一块，
  凑不出连续 10MB，机器明明还有富余却只能报错。

虚拟地址一次性解决这三件事，它本质是一种**契约式的欺骗**：

> 每个程序都使用"从 0 开始、连续、辽阔"的假地址空间。
> 硬件（MMU）在每次访问时偷偷把假地址翻译成真实的物理位置。

这带来三个直接收益：

| 收益 | 机制 | 你会在本教程哪里用到 |
|---|---|---|
| **隔离** | 每个进程一张独立的翻译表（页表），谁的表里没有映射，谁就访问不到 | 第 04 章用户态进程、本章 5.8 |
| **位置无关** | 程序永远以为自己在低地址，物理位置随便摆；两个程序"同地址"互不干扰 | 第 12 章所有程序都加载在 `0x100` |
| **非连续 + 按需** | 虚拟上连续，物理上可以零散拼凑；用到哪页才分配哪页 | `malloc` 扩展、`fork` 的写时复制（第 07 章） |

一个贴切的类比：**虚拟地址像酒店的房间号，物理地址像真实的楼层坐标**。
每位客人都以为自己在"301 房"（假象一致），酒店（内核）拿着花名册（页表）
决定每个房间号实际对应哪间屋子；换客人只需换花名册，屋子本身不用动。

记住这句话，后面所有细节都是它的展开：
**虚拟地址是进程与内存之间的一层"翻译契约"，页表是翻译词典，
切换进程 = 换词典。**

## 5.3 MMU 与页表：翻译机器

CPU 每次访问内存用的地址叫**虚拟地址（VA）**。MMU 是 CPU 里的一个硬件模块，
它在访问真正发生前，把虚拟地址**翻译**成**物理地址（PA）**：

```
程序: ldr x0, [0x1000]          （虚拟地址）
            │
            ▼  MMU 查页表
内存: 物理地址 0x9ABF1000       （真实位置）
```

翻译规则写在**页表（Page Table）**里，由操作系统维护。规则是**分页**的：
虚拟内存被切成固定大小的**页**，页表说明"每一页映射到哪块物理内存，
权限是什么（可读/可写/可执行/是否允许 EL0 访问）"。

页大小（`PAGE_SIZE`）按架构而定：ARM32/x86/RISC-V 固定 4KB；AArch64 可在
构建时选 4/16/64KB（各板 `kernel/config.mk` 里的 `PAGE_SIZE` 变量）——
raspi5/8gen3/orin/machine.virt 用 16KB，raspix 限 4KB。本章以 4KB 粒度为例。

这就实现了隔离：进程 A 的页表里，根本没有内核内存的映射——
A 想访问也无路可走（MMU 直接抛异常，交给第 04 章的异常机制处理）。

### AArch64 的四级页表

AArch64 用 **4 级页表**（像目录套目录）翻译 48 位虚拟地址
（4KB/16KB 粒度为 4 级，64KB 粒度为 3 级；下图以 4KB 为例）：

```
虚拟地址 48 位:
┌────────┬────────┬────────┬────────┬────────────┐
│ L0 索引 │ L1 索引 │ L2 索引 │ L3 索引 │ 页内偏移    │
│  9 位   │  9 位   │  9 位   │  9 位   │  12 位     │
└────────┴────────┴────────┴────────┴────────────┘
    │         │         │         │          │
    ▼         ▼         ▼         ▼          ▼
  L0表 ──► L1表 ──► L2表 ──► L3表 ──► 4KB物理页内的偏移
```

两个关键寄存器：
- `TTBR0_EL1`：管**低地址空间**（虚拟地址 0 开始，给用户进程用）；
- `TTBR1_EL1`：管**高地址空间**（虚拟地址最高位为 1 的区域，给内核用）。

所以 EwokOS 的约定是：**用户程序在低地址，内核在高地址**。

## 5.4 EwokOS 的内存布局

看 [mmudef.h](../../kernel/platform/aarch64/arch/common/include/mm/mmudef.h)
和 [mmu.h](../../kernel/kernel/include/mm/mmu.h)：

```c
#define KERNEL_BASE  0x4000000000ull   // 256GB 处：内核虚拟地址起点
// MMIO 紧跟在内核可用内存区 + kmalloc 窗口之后（AArch64）
#define MMIO_BASE    (KERNEL_BASE + MAX_USABLE_MEM_SIZE + KMALLOC_MAX_SIZE)
// 32 位平台（arm/x86/riscv）不预留 kmalloc 窗口：
//   MMIO_BASE = KERNEL_BASE + MAX_USABLE_MEM_SIZE
```

整体布局（AArch64）：

```
高地址（TTBR1 管辖，内核专用）
┌──────────────────────────────────────┐
│ MMIO 区    设备寄存器（串口/SD卡/中断）│ ← MMIO_BASE，映射到设备物理地址
├──────────────────────────────────────┤
│ kmalloc 区  内核堆（小对象分配）        │
├──────────────────────────────────────┤
│ 可分配物理内存的直接映射区              │ ← 内核视角的"物理内存窗口"
├──────────────────────────────────────┤
│ 内核页目录区（所有进程的页表都放这）     │
├──────────────────────────────────────┤
│ 内核镜像（代码+数据）                  │ ← KERNEL_BASE
└──────────────────────────────────────┘
低地址（TTBR0 管辖，每个进程各不相同）
┌──────────────────────────────────────┐
│ 进程代码、数据、堆、栈……               │ ← 每个进程自己的视图
└──────────────────────────────────────┘
```

为什么内核放高地址？**切换进程时只需要换低半部分的页表，
高半部分（内核）所有进程共享**——本章 5.8 节的 `arch_set_proc_vm` 就是这么干的。

## 5.5 启动第一关：启动页表

CPU 上电时 MMU 是关的，虚拟地址 = 物理地址。但内核代码是按
"高地址（KERNEL_BASE）"编译的，不开 MMU 就跑不起来。这是经典的鸡生蛋问题，
EwokOS 的解法：**先用最简单的页表开 MMU，再换正式页表**。

看 [start.c](../../hardwares/raspix/kernel/bsp/start.c) 的 `_boot_start`：

```c
void _boot_start(void) {
    boot_pgt_init();
    set_boot_pgt(0, 0, 64*MB, 0);                  // ① 低地址恒等映射 64MB
    set_boot_pgt(KERNEL_BASE, 0, 64*MB, 0);        // ② 内核高地址也映射前 64MB
    switch(cpu_part()){                             // ③ 按 CPU 型号映射设备寄存器
        case ARM_CPU_PART_CORTEX_A72:               //    Pi4
            set_boot_pgt(MMIO_BASE, PIX4_MMIO_PHY, PIX_MMIO_SIZE, 1);
            break;
        default:                                    //    Pi2/Pi3
            set_boot_pgt(MMIO_BASE, PIX3_MMIO_PHY, PIX_MMIO_SIZE, 1);
            break;
    }
    load_boot_pgt((ewokos_addr_t)startup_page_dir); // ④ 装载页表、打开 MMU
}
```

解读：
- ① 让"虚拟地址 0~64MB = 物理地址 0~64MB"，这样当前正在跑的代码切换页表后不会断；
- ② 让内核能按编译时的高地址（KERNEL_BASE）访问同一块物理内存；
- ③ 把设备物理地址（Pi3 是 `0x3F000000`）映射到高地址的 MMIO 区，
  注意最后一个参数 `is_dev=1`：**设备内存不能缓存**，必须每次真实读写；
- ④ `load_boot_pgt` 在 [boot.S](../../kernel/platform/aarch64/arch/v8/boot.S) 里：

```asm
load_boot_pgt:
    ldr x1, =MAIR1VAL
    msr mair_el1, x1     ; 定义内存属性（普通内存可缓存 / 设备内存不缓存）
    msr ttbr0_el1, x0    ; 装入页表基地址
    msr tcr_el1, x0      ; 配置页表格式（页粒度、48 位地址……）
    mrs x0, sctlr_el1
    ldr x1, =SCTLREL1VAL
    orr x0, x0, x1       ; M=1（开 MMU）+ C=1（开数据缓存）+ I=1（开指令缓存）
    msr sctlr_el1, x0
    ret                  ; 从这一刻起，所有内存访问都要经过翻译了
```

## 5.6 正式内核页表

启动页表只是应急。`_kernel_entry_c` 里随即建立正式的、完整的内核页表
（[kernel.c](../../kernel/kernel/src/kernel.c)）：

```c
static void set_kernel_vm(page_dir_entry_t* vm) {
    memset(vm, 0, PAGE_DIR_SIZE);
    // 内核镜像
    map_pages(vm, KERNEL_BASE, _sys_info.phy_offset, V2P(KERNEL_IMAGE_END),
              AP_RW_D, PTE_ATTR_WRBACK_ALLOCATE);
    // 内核页目录区
    map_pages(vm, KERNEL_PAGE_DIR_BASE, ...);
    // 内核堆
    map_pages(vm, KMALLOC_BASE, ...);
    // MMIO（注意权限：只有内核可访问，设备属性不缓存）
    map_pages_size(vm, _sys_info.mmio.v_base, _sys_info.mmio.phy_base,
                   _sys_info.mmio.size, AP_RW_D, PTE_ATTR_DEV);
}
```

`map_pages` 就是"写页表"：逐级分配/填写 L0~L3 表项。
页表项（**PTE**，Page Table Entry）里除了物理地址，还带属性位：

| 属性 | 作用 |
|------|------|
| `AP_RW_D` | 只允许内核（特权级）读写，EL0 访问即异常 |
| `AP_RW_RW` | 内核和用户都能访问 |
| `PTE_ATTR_WRBACK` | 普通内存，启用缓存 |
| `PTE_ATTR_DEV` | 设备内存，禁止缓存、禁止乱序 |

之后 `set_translation_table_base(V2P(_kernel_info.kernel_vm))`
把新页表装入 `TTBR1_EL1`，旧页表光荣退役。

## 5.7 物理页分配器：kalloc 与内核堆

有了页表，还需要有人管理"哪些物理页空闲"。EwokOS 有两层分配器，
各管各的事：

1. **`kalloc`**（[kalloc.c](../../kernel/kernel/src/mm/kalloc.c)）：
   以物理页（PAGE_SIZE）为单位，专门给**页表本身**分配内存（因为给普通内存分配页表时，
   普通内存管理器可能还没就绪）；
2. **`kmalloc`**（[kmalloc.c](../../kernel/kernel/src/mm/kmalloc.c)）：
   内核堆，分配任意大小的小对象（结构体、字符串），类似用户态的 `malloc`。

### kalloc 的两级设计：整页 + 1KB 小块

如果内核只想分 1 个 128 字节的结构体，给整整一页（4KB 甚至 16KB）太浪费。
所以 `kalloc` 在"整页"之外还维护了一套 **1KB 小块**机制：

```
kalloc
 ├─ 整页路径：_free_list_page —— 一个链表，每个节点就藏在一个空闲页的开头
 │            （页反正闲着，拿它的头 8 字节当"下一个空闲页"的指针）
 └─ 小块路径：把一个物理页切成 1KB 块（4KB 页 4 块、16KB 页 16 块），
              用 split_page_meta_t 记录"这页被切了、哪几块空着"（free_mask）
              需要小块就从这里拿，块全部还回去就整页归还
```

**技巧在于"元数据复用空闲内存本身"**：空闲页/空闲块的链表节点
直接写在空闲内存里，不额外占空间。这是裸机内存管理器的经典手法。

### 页引用计数：`_pages_ref`

kalloc.c 顶部有一个全局数组：

```c
pages_ref_t _pages_ref;   // 每个物理页一个计数器
inline uint32_t page_ref_index(ewokos_addr_t paddr) {
    return (paddr - _pages_ref.phy_base) / PAGE_SIZE;
}
```

它记录**每个物理页当前被几份页表引用**。平时都是 1；
`fork()` 做写时复制时会把它加到 2（父子共享）。这个数字是
后面"谁先写谁复制"判决的唯一依据——第 07 章会用到。

### reserve 区间与专用页表池

有两类调用方需要*物理连续*段：shm 段和 `dma_alloc`。它们的区间
（RAM 顶端的 shm 区间、低位 `sys_dma` 窗口）在启动填充*之前*通过
`kalloc_reserve_range()` 注册，启动追加时逐页就地路由，整页空闲链表
直接按 **[general | shm-reserve | dma-reserve]** 构建：通用分配先消耗 general 段，
reserve 只作兜底（先 shm 后 dma）。这样不可移动的内核页就进不了
压缩（第 33 章）必须能赢得窗口的那些区间。

页表页还有一层额外保护：**专用池**（`kalloc_pt_pool_init()`）在启动时
从 general 空闲链表头部切出 `max(128, pages/128)` 页，通过
`kalloc_page_table()` / `kfree_page_table()` 供应。页表页被父级 TABLE
描述符引用而非叶子 PTE，压缩搬不动它们（`refs == 0`）；把它们圈在固定
区域里，就永远不会撒进压缩窗口。池页在占用位图里永久置「忙」，连续段
扫描和压缩目的地看不到它们；每页一个归属位，释放时据此路由回池或通用
分配器（池耗尽则回退 `kalloc_page()`）。ARM32 的页表是 1KB
`kalloc1k` 小块，不启用池。

### kmalloc：内核堆

`kmalloc` 管理 `KMALLOC_BASE` 到 `KMALLOC_END` 这一整段虚拟地址
（[kmalloc.c](../../kernel/kernel/src/mm/kmalloc.c)）。它复用了一个
通用的 `malloc_t` 分配器框架，只需提供 4 个回调：

```c
_kmalloc.expand   = km_expand;    // 不够时把堆尾往后推（不能越过 KMALLOC_END）
_kmalloc.shrink   = km_shrink;    // 缩容时把堆尾往前收
_kmalloc.get_mem_tail = km_get_mem_tail;  // 当前堆用到哪
_kmalloc.get_mem_top  = km_get_mem_top;   // 堆的上限在哪
```

也就是说，**内核堆和用户态 `malloc` 用的是同一套"链表+首适配"算法**，
只是"向谁要新内存"的回调不同。看懂一个，等于看懂两个。

### 共享内存与缺页：按需分配的两条路

`malloc` 扩展、`fork` 写时复制，都靠"**先用后给**"的懒分配：

- **共享内存（shm）**：[shm.c](../../kernel/kernel/src/mm/shm.c)
  提供 `shm_get`（创建/找到一段共享内存）、`shm_proc_map`（把它映射进
  某进程页表）、`shm_contig_phy_addr`（查这段内存的物理地址——给
  DMA 用，见第 13 章）。两进程映射同一物理页，就能零拷贝交换大数据；
- **缺页异常**：访问一个"虚拟地址已登记、但物理页还没分"的页，
  MMU 抛异常，内核在异常处理里**现场分配一页、填好页表、重跑那条指令**。
  用户程序完全无感——这就是"用到哪页才分配哪页"的落地。

`_kernel_entry_c` 中的初始化顺序体现了分层：

```c
kmalloc_init();              // 先开最小内核堆，才能创建各种数据结构
...
init_allocable_mem();        // 把剩余物理内存全部纳入管理
```

## 5.8 进程的独立内存：set_vm 与 arch_set_proc_vm

每个新进程需要自己的页表。共享入口是
[kernel.c 里的 set_vm](../../kernel/kernel/src/kernel.c)，它把活派给一个 arch 钩子
（声明在 [kernel/kernel.h](../../kernel/kernel/include/kernel/kernel.h)）：

```c
/* weak 默认实现：重建完整的内核映射 + 可分配内存直接映射。
   riscv 以及任何没有共享高半部的架构用它；x86/aarch64/arm 在
   kernel/platform/<arch>/arch/common/src/kernel_arch.c 里覆盖它。 */
__attribute__((weak)) void arch_set_proc_vm(page_dir_entry_t* vm) {
    set_kernel_vm(vm);
    map_allocable_pages(vm);
}

void set_vm(page_dir_entry_t* vm) {
    arch_set_proc_vm(vm);
}
```

AArch64 的覆盖版（[kernel_arch.c](../../kernel/platform/aarch64/arch/common/src/kernel_arch.c)）
直接共享内核高半部页表而不重建（它过去就是内联在 kernel.c 里的
`clone_kernel_vm()`）：

```c
void arch_set_proc_vm(page_dir_entry_t* vm) {
    uint32_t kernel_l1_base = PAGE_ROOT_INDEX(KERNEL_BASE);
    memset(vm, 0, PAGE_DIR_SIZE);

    // 高半部分（内核）：直接复制内核页表指针——所有进程共享同一份内核映射
    for(uint32_t i = kernel_l1_base; i < PAGE_DIR_NUM; i++)
        vm[i] = _kernel_info.kernel_vm[i];

    // 低半部分（用户）：空的，等待进程自己的代码/数据/堆/栈映射进来
    //（外加公共的 DMA 窗口）
    ...
}
```

于是每个进程的世界是：

```
进程 A 的页表                      进程 B 的页表
┌──────────────────────┐          ┌──────────────────────┐
│ 低半部：A 的代码/数据  │          │ 低半部：B 的代码/数据  │  ← 互不可见
├──────────────────────┤          ├──────────────────────┤
│ 高半部：内核（共享）   │ ════════ │ 高半部：内核（共享）   │  ← 同一份
└──────────────────────┘          └──────────────────────┘
```

进程切换时只需切换 `TTBR0`（低半部页表基址），内核部分纹丝不动。

### 根页表从哪来：vm_root_alloc 与 ASID

根页表按进程按需分配。[proc.c](../../kernel/kernel/src/proc.c)
的 `proc_init_space()` 用 `vm_root_alloc()` 申领：

- 多数架构上 `PAGE_DIR_SIZE == PAGE_SIZE`，一页就是整个根表；
  它来自专用页表池（`kalloc_page_table()`，§5.7），退出时归还回池。
- ARM32 的 L1 表有 16KB，且 TTBR 要求它**按自身大小对齐**；
  这段多页连续内存仍来自 `kalloc_contig`——它只保证页对齐，所以多申领
  几页对齐余量，再在内部把表对齐摆放。

同一调用还从一个 128 槽位图（`asid_alloc()`）里给空间分配 **ASID**；
新 ASID 会先 `flush_tlb_asid()` 一遍，免得上一任持有者的残留还在。进程
退出时，收尸路径释放根表连续段（`vm_root_free()`）并归还 ASID
（`asid_free()`）。位图用尽时空间拿到 ASID 0，切换就走本核全量 TLB
失效——正确，只是慢些——所以活跃地址空间数没有硬上限（TLB 一侧见第 23 章）。

### 进程运行期：内存如何按需增长

一个用户进程的内存不是一次给足的，而是**用多少、要多少**。三条增长路径：

1. **`malloc` 扩容**：用户态 `malloc` 的堆用完了，库函数发
   `SYS_MALLOC_EXPAND` 系统调用（第 08 章），内核在低半部
   **分配物理页 + 写页表**，把堆尾往后推；
2. **缺页懒分配**：栈、共享内存等"已预留虚拟地址但还没给物理页"的区域，
   第一次真正访问时触发缺页，内核现场补一页——省得一次性分足；
3. **`fork` 写时复制**：子进程刚出生时页表指向父亲的物理页（只读），
   谁先写，内核就给谁**复制出一份新页**再改写。多数子进程
   `fork` 后立刻 `exec`，那份"复制"永远没发生——这正是省内存的关键。

一句话总结本章的内存观：**虚拟地址负责"看起来连续、辽阔、独占"，
页表负责"翻译"，物理页分配器负责"真给"，引用计数负责"谁该复制"**。
四者配合，才有了"每个进程都以为自己独占内存"的幻觉。

## 5.9 动手练习

1. 打开 [mmu.h](../../kernel/kernel/include/mm/mmu.h)，
   找出 `KERNEL_BASE`、`MMIO_BASE`、`KMALLOC_BASE` 的定义，画出你自己的内存布局图；
2. 启动系统后观察启动日志里 `show_config()` 打印的地址范围，
   与你的图对照（`kernel image`、`kmalloc`、`mmio_base` 各是哪些地址）；
3. 思考题：如果两个进程的某页虚拟地址映射到**同一块物理内存**，能做什么？
   （答案：共享内存——EwokOS 的 `shm` 机制，第 13 章图形系统会用到。）

## 5.10 本章小结

- 虚拟地址是一层翻译契约：隔离、位置无关、非连续按需分配三大收益；
- MMU 依据页表把虚拟地址翻译成物理地址，页表由内核维护；
- AArch64 用 4 级页表，`TTBR0` 管用户低地址，`TTBR1` 管内核高地址；
- EwokOS 内核位于 `KERNEL_BASE=0x4000000000`，MMIO 紧随其后；
- 启动时先用最小页表开 MMU，再建立正式内核页表；
- `kalloc` 管物理页（整页+1KB 小块两级），`kmalloc` 管内核堆；
- `_pages_ref` 页引用计数支撑写时复制；`shm` 与缺页是"按需分配"的两条路；
- 每个进程共享内核高半部页表，拥有私有低半部——隔离与效率兼得。

下一章：中断与定时器——让内核拥有"时间"，能够及时响应外部事件。
