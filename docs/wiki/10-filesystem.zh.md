# 10 文件系统与存储设备

> 语言: [English](10-filesystem.md) | **中文**
>
> 本章目标：理解数据如何从 SD 卡上的磁比特变成程序里的字节。
> 覆盖三层：SD 卡硬件驱动 → ext2 文件系统解析 → VFS 虚拟文件系统。
> 本章术语（VFS/inode/ext2/扇区/块/超级块/挂载…）见 [附录·术语表](99-glossary.zh.md)。

## 10.1 存储的三层抽象

```
┌────────────────────────────────────────────────┐
│ 应用看到的：  /etc/passwd 这样的路径与文件        │  ← VFS（vfsd 进程）
├────────────────────────────────────────────────┤
│ 文件系统：    inode、目录、块（4KB）              │  ← ext2/ext3（sdfsd 进程）
├────────────────────────────────────────────────┤
│ 块设备：      按 512 字节扇区读写的 SD 卡         │  ← SD 卡驱动
└────────────────────────────────────────────────┘
```

每一层只依赖下一层的接口。这样换文件系统、换存储介质都不影响其他层。

## 10.2 SD 卡是怎么读写的

SD 卡本质上是一串可以按扇区（512 字节）读写的存储器，
挂在树莓派的 SD 控制器上（Pi2/Pi3 是 SDHOST/EMMC 控制器）。
驱动依然是第 03 章的套路——写 MMIO 寄存器：

```
发命令（CMD17=读单块 / CMD18=读多块）
    → 等状态寄存器显示"完成"
    → 从数据寄存器把 512 字节搬出来
```

树莓派的实现在
[bsp/sd.c](../../hardwares/raspix/kernel/bsp/sd.c) 与
[bcm283x/src/sd.c](../../hardwares/raspix/kernel/lib/bcm283x/src/sd.c)（含初始化序列、
时钟协商等繁琐细节，初学可跳过内部，记住接口）：

```c
int32_t sd_read(uint32_t block, void* buf, uint32_t buf_size);
int32_t sd_write(uint32_t block, const void* buf, uint32_t buf_size);
```

> 微内核趣闻：启动早期内核需要亲自读 SD 卡（读配置、读 init），
> 所以内核里有一份 SD 驱动；系统跑起来后，用户态的 `sdfsd`
> 通过 `SYS_MEM_MAP_NOCACHE` 把 SD 控制器寄存器映射进自己的内存，
> 再实现一份用户态驱动。两套代码服务不同阶段。

### 10.2.1 扇区缓存：三层，全部写穿透

卡命令很慢，而 ext2/ext3 会反复读同一批元数据（超级块、组描述符、
位图、inode 表），所以每一级都带读缓存。它们全部是**写穿透**的：
写先落卡；成功则刷新缓存副本，失败则失效覆盖范围，绝不端出旧数据。
缓存从不推迟写。

1. **内核启动窗口** —— [bsp/sd.c](../../hardwares/raspix/kernel/bsp/sd.c)
   只保留一个小的连续窗口（随机读 8 扇区，读转为顺序后扩到 32 扇区）。
   只读，仅服务启动早期。
2. **BSP 页缓存** —— 各机器的
   [bsp_sd.c](../../hardwares/raspix/system/libs/bsp/src/bsp_sd.c) 用三级
   radix 表缓存 4KB 页（8 扇区），未命中用 CMD18 批量填充。大块顺序读
   直接旁路进调用者缓冲区，批量数据挤不掉热元数据。带这层缓存的机器
   会禁用下面的通用缓存。
3. **通用 libsd 扇区缓冲** ——
   [sd.c](../../system/basic/libs/sd/src/sd.c) 为没有 BSP 缓存的移植
   （x86、k3、rk3128、qemu.riscv、orin SD）提供兜底缓存。它同样按页
   组织：一次 4KB 分配覆盖 8 扇区，配逐扇区有效位（填充绝不超出调用者
   请求的范围）；≥32 扇区的未缓存连续段在读、写两个方向都流式旁路
   （旁路写仍会失效范围内已驻留的副本）；淘汰按单页老化，只释放冷页
   到半预算，而不是整块清掉 512KB。所有 IO 由一把互斥锁串行化，
   因为 sdfsd 要服务并发的 IPC 工作线程。

## 10.3 ext2：扇区之上如何组织文件

裸扇区只有编号（0, 1, 2, ...），"文件"概念需要数据结构来表达。
EwokOS 使用经典的 **ext2**（SD 镜像是 `mke2fs` 生成的）。
下面按"磁盘上真实长什么样"讲透。

### ① 整体布局：超级块 + 块组

```
SD 卡分区
├── 超级块 superblock        全局元信息：块大小、inode/块总数、魔数 0xEF53
├── 块组 0 (block group)
│   ├── 块位图               哪些数据块被占了（1=占 0=空）
│   ├── inode 位图           哪些 inode 被占了
│   ├── inode 表             一排 inode（档案），每个固定 128 字节
│   └── 数据块               真正的文件内容
├── 块组 1 ...               （结构重复，便于局部损坏时恢复）
```

对应 [ext2head.h](../../kernel/lib/ext2/include/ext2head.h) 的三个核心结构：

```c
typedef struct ext2_super_block {   // 超级块：整盘"说明书"
    uint32_t s_inodes_count;        // 共多少 inode
    uint32_t s_blocks_count;        // 共多少块
    uint32_t s_log_block_size;      // 块大小 = 1024 << 这个值
    uint16_t s_magic;               // 0xEF53，验明正身
    ...
} SUPER;

typedef struct ext2_inode {         // inode：单个文件的"档案"
    uint16_t i_mode;                // 类型+权限（目录/文件/可读写…）
    uint32_t i_size;                // 文件大小（字节）
    uint32_t i_block[15];           // ★数据块指针数组（见下）
    ...
} INODE;

typedef struct ext2_dir_entry_2 {   // 目录项："文件名 → inode 号"
    uint32_t inode;
    uint8_t  name_len;
    char     name[255];
} DIR;
```

### ② inode 如何指向数据：直接 + 间接

`i_block[15]` 不是都直接存数据块，而是分层：

```
i_block[0..11]  → 直接指向 12 个数据块（小文件到此为止）
i_block[12]     → 一级间接：指向一个"全是块号的块"（再多 ~1024 个块）
i_block[13]     → 二级间接（超大文件）
i_block[14]     → 三级间接（极少用到）
```

小文件一个 inode 就够了；大文件顺着间接指针一层层找。
**这就是"文件可以任意大、且物理上不必连续"的秘密**。

### ③ 目录 = 特殊的文件

目录的"内容"就是一串目录项。读 `/etc/passwd` 其实是三步链式查找：

```
读 "/" 目录（根 = inode 2）→ 扫目录项，找到 "etc" 对应的 inode 号
读 /etc 目录               → 扫目录项，找到 "passwd" 对应的 inode 号
读该 inode                → 按 i_block 指针列表把数据块逐块读出
```

### ④ 内核里的读文件算法

内核自带一份**只读**的 ext2 实现（[kernel/lib/ext2/](../../kernel/lib/ext2/)），
启动时用来读配置和 `/sbin/init`。看
[ext2read.c](../../kernel/lib/ext2/src/ext2read.c) 的关键函数链：

```
sd_read_ext2(fname, &size)          ← 入口：给路径，要内容
  └─ ext2_init：读超级块、验证魔数、算出块组数、载入所有块组描述符
  └─ ext2_readfile
      └─ ext2_ino_by_fname          ← 把路径变成 inode 号
          └─ split_fname("/etc/passwd") → ["etc","passwd"]
          └─ 逐级 search()：读当前目录，线性扫描目录项匹配文件名
      └─ get_node_by_ino            ← 按 inode 号定位并读出 INODE
      └─ ext2_read(node, buf, n, off) ← 按 i_block 逐块读进 buf
```

底层读块靠 `read_block` 函数指针——内核启动阶段它就是
"调 SD 驱动读 512 字节扇区"。看 [loadinit.c](../../kernel/loadinit/sd/loadinit.c)：

```c
int32_t load_init_proc(void) {
    const char* prog = "/sbin/init";
    char* elf = read_fs(prog, &sz);        // ★在 SD 卡的 ext2 里找文件
    if(elf != NULL) {
        proc_t *proc = proc_create(TASK_TYPE_PROC, NULL);
        proc->info.uid = 0;                // init 以 root（uid 0）运行
        int32_t shm_id = shm_get(0, sz, 0666); // ELF 拷进共享内存
        memcpy(shm_proc_map(proc, shm_id), elf, sz);
        proc_load_elf(proc, NULL, shm_id, sz); // 从 shm 解析 ELF 建立进程（第 07 章）
        ...
    }
}
```

**这是内核最后一次亲自碰文件系统**——之后一切文件操作都交给用户态了。

## 10.4 VFS：一切皆文件的统一入口

用户态的文件系统架构：

```
         ┌──────────────┐
应用 ──► │    vfsd       │ 挂载表：  /      → sdfsd (SD卡 ext2)
         │  （路由器）    │          /tmp   → ramfsd (内存盘)
         └──┬───────┬───┘          /dev/* → 各设备驱动进程
            │       │
        ┌───▼──┐ ┌──▼───┐
        │ sdfsd │ │ramfsd│ ...   每个挂载点是一个独立的 IPC 服务
        └──────┘ └──────┘
```

- **`vfsd`**（[vfsd.c](../../system/basic/sys/vfsd/vfsd.c)）：维护挂载表，
  解析路径，把请求转发给对应挂载点的服务。它自己**不实现任何文件系统**；
- **`sdfsd`**：ext2/ext3 的完整实现（读写）；
- **`ramfsd`**：内存文件系统（`/tmp`）；
- **设备即文件**：`/dev/tty0`（串口）、`/dev/timer`、`/dev/log`……
  每个都是一个驱动进程提供的虚拟文件。`printf` 最终变成对某个
  `/dev/*` 的写操作——这就是 Unix "一切皆文件" 哲学的微内核版。

### 挂载表长什么样

`vfsd` 里的挂载表就是一个数组，每行是一个 `mount_t`
（[fsinfo.h](../../system/basic/libc/libewoksys/ewoksys/include/ewoksys/fsinfo.h)）：

```c
typedef struct {
    int32_t pid;                  // 这个挂载点由哪个服务进程提供
    ewokos_addr_t org_node;       // 该文件系统里的"根节点"句柄
    char org_name[FS_FULL_NAME_MAX];  // 挂载路径，如 "/"、"/tmp"
} mount_t;
```

收到路径 `/tmp/a.txt` 时，`vfsd` 找**最长的匹配前缀** `/tmp`，
把请求转给 `ramfsd`（它的 `pid`），并把 `/a.txt` 作为"相对该挂载点"的
路径传过去。路径里每个节点还有一个 `fsinfo` 结构记录
类型（目录/文件/字符设备/块设备）、归属的挂载服务、状态等。

### 文件操作 = 一组固定的命令号

所有文件操作都收敛成一组枚举 `FS_CMD_*`，走第 09 章的 IPC：

```c
enum {
    FS_CMD_NONE = 0,
    FS_CMD_OPEN,        // 打开
    FS_CMD_STAT,        // 查属性
    FS_CMD_CREATE,      // 新建
    FS_CMD_CLOSE,       // 关闭
    FS_CMD_READ,        // 读
    FS_CMD_WRITE,       // 写
    FS_CMD_SEEK,        // 移动读写位置
    FS_CMD_UNLINK,      // 删除
    FS_CMD_FLUSH,       // 刷缓冲
    ...
};
```

于是 `read(fd, buf, n)` 在底层就是：

```
libc → ipc_call(挂载点服务的pid, FS_CMD_READ, 打包{fd, n})
     → 服务进程读数据 → 把字节塞进 proto_t 返回
     → libc 解包到 buf
```

**文件系统的"API"被压成了一张命令号表**，任何语言、任何进程
都能靠发 IPC 用上它。设备文件同理——`FS_CMD_DEV_CNTL` 还能
给驱动发"厂商自定义命令"（比如弹出 U 盘）。

### 每进程 fd 表：O(1) 槽位 + 惰性 fd 数组

`vfsd` 还保管着**所有**任务的 fd 元数据：一张按 pid 索引的槽位表
`_proc_fds_table`（[vfsd.h](../../system/basic/sys/vfsd/vfsd.h)），
启动时按 `max_task_num`（内核的任务上限，第 07 章）一次性分配。
查某个任务的 fd 状态是 O(1) 的——`&_proc_fds_table[pid]`，无需查找。
每个槽位（`proc_fds_t`）记录任务的 uuid、状态、归属 pid
（线程共享其 PROC 的 fd）、读写等待者，以及一个指向 fd 数组的指针：

```c
typedef struct {
    uint32_t uuid;
    uint32_t state;
    int32_t owner_pid;
    wait_entry_t read_waiter;
    wait_entry_t write_waiter;
    file_t* fds;   /* 任务装入第一个 fd 之前一直是 NULL */
} proc_fds_t;
```

fd 数组（`MAX_OPEN_FILE_PER_PROC` = 128 个 `file_t`）是**惰性分配**的。
过去它内嵌在每个槽位里——每槽 ~19 KB，4096 任务上限下整张表 ~78 MB，
哪怕大多数任务从不打开文件。现在每槽只有 ~100 字节
（上限下整表 ~400 KB），只有真正持有 fd 的任务才付出数组的开销：

- **首次使用时实体化**：写路径调用 `vfs_fds_ensure()`
  （[fd.c](../../system/basic/sys/vfsd/fd.c)）——`vfsd_open()` 装入 fd
  之前，以及 fork 继承 fd 时的 `do_vfs_proc_clone()`
  （[proc_handlers.c](../../system/basic/sys/vfsd/proc_handlers.c)，
  即第 07 章的 `VFS_PROC_CLONE` 握手）。父进程 `fds == NULL`
  说明没有可继承的 fd，子进程的数组也就不会分配。
- **NULL 读起来和全空数组一模一样**：每个读者都做了防护——
  `vfs_get_file()` 返回 NULL（无此 fd），`get_free_fd()` 直接答 3
  （第一个非 stdio 的 fd 空闲）。读者分不清"从未用过"和"全空"的槽位。
- **槽位回收时释放**：`clear_zombie()`
  （[proc.c](../../system/basic/sys/vfsd/proc.c)）先关闭死者的 fd、
  摘掉等待者，然后 `free()` 数组并把槽位标回 UNUSED。
  下一个占用者首次使用时重新实体化；异步驱动 job 在碰槽位前会
  复查 `fds != NULL`，已回收任务遗留的 job 只会发现无事可做。
- **OOM 只降级单个操作，绝不拖垮系统**：`calloc` 失败时，
  这一次 open 返回 -1；fork 时子进程不继承 fd（记日志），
  而 fork 本身——内核里已经完成——依然成功。
  与内核的 OOM 策略（第 07 章）一致。

## 10.5 覆盖写、截断与缓存一致性

读文件是简单的一半；难的是用更短的字节数覆盖已有文件。
如果写路径只是从偏移 0 写入新数据，旧尾部会留在磁盘上，因此
`open(O_TRUNC)`、`truncate()`/`ftruncate()` 以及协议层的“设置大小”
请求都必须真正到达文件系统——同时元数据缓存不能在变更后继续
返回旧 inode 或旧块指针。

三条路径配合完成：

1. **`open(..., O_TRUNC)`** —— `libc` 的 `_open()` 通过 `FS_CMD_OPEN`
   把标志转给 `sdfsd`；`sdext_open()` 调 `ext3_truncate()` 并刷新缓存的
   inode。VFS 的 `fd` 会带上打开标志和由 `vfsd` 分配的打开文件描述符
   编号（`odid`），后续 `ftruncate()`/`fstat()` 才知道文件是怎么打开的。
   （SFTP 服务器对已存在文件带 `SSH_FXF_TRUNC` 打开时同样要向挂载服务
   下发 `dev_open()`——只清 `vfsd` 缓存里的 `stat.size` 不够。）
2. **`truncate(path, size)` / `ftruncate(fd, size)`** —— EwokOS 没有专门
   的“设置大小”IPC 命令，`libc` 的 `ftruncate` 走一条简单直接的路：
   缩小时先保存要保留的前缀，再以 `O_WRONLY | O_TRUNC` 重新打开文件，
   把前缀写回。读取前缀时用另外打开的 `O_RDONLY` 描述符，而不是调用者
   的 `fd`——因为以 `O_WRONLY` 打开的 `fd` 无法回读。
3. **SFTP `SETSTAT` / `FSETSTAT`** —— OpenSSH 9.9 的 `scp`（SFTP 模式）
   覆盖已存在目标时用 `WRITE | CREAT` 打开，**不带 `TRUNC`**，写完新
   数据后再发一条带 `SSH_FILEXFER_ATTR_SIZE` 的 `FSETSTAT` 把文件截到
   新长度。EwokOS 的 SFTP 服务器因此完整解析整个属性块（大小、uid/gid、
   权限、时间），并在两种请求里都处理 `ATTR_SIZE`：先 flush 句柄，再调
   `ftruncate()`/`truncate()`。

文件系统侧 `sdfsd`/`ext3` 有多层读缓存（inode 缓存、间接块缓存、
日志/延迟写块缓存），一致性遵循与 §10.2.1 相同的“变更后绝不返回旧
元数据”原则：

- inode 缓存命中仅在缓存的 inode 号匹配时有效；已被释放/解除链接的
  inode（`i_links_count == 0`、`i_dtime != 0`）拒绝重新打开，而不是
  复用；
- 仍有打开引用的节点不允许 unlink（ext3 没有 orphan list，返回 `EBUSY`，
  保留磁盘项供重试）；成功 unlink 或磁盘项已消失的陈旧节点会丢掉
  VFS 节点的 inode 缓存项并回收节点，而不是无限重试；
- 间接块读缓存不会缓存仍有日志副本悬挂的块；存在脏日志副本时绕过
  已缓存的旧间接块。

在 8gen3 真机上实测：用 19 字节覆盖 200000 字节的文件后文件为 19 字节
（无旧尾）；19 B → 5000 B → 19 B 双向覆盖与新建上传的远端 md5 均与
宿主一致。shell 的 `>` 重定向（第 11 章）走同一条 `O_TRUNC` 路径——
对 5000 字节文件执行 `echo B > t.txt` 后读回 1 字节。

## 10.6 跟着做：观察文件系统

启动系统后：

```
> ls /                  # 看根目录
> cat /etc/passwd       # 读文件：走 vfsd → sdfsd → SD 卡
> echo hi > /tmp/a.txt  # 写文件：走 vfsd → ramfsd → 内存
> cat /tmp/a.txt
> df                    # 查看挂载表
```

每个命令背后都是多次 IPC 调用。可以用 `svcinfo` 看服务进程列表，
把命令和挂载表对上。

## 10.7 动手练习

1. 用 `df` 查看挂载表，画出本系统的"挂载树"；
2. 读 [vfsd.c](../../system/basic/sys/vfsd/vfsd.c) 的挂载表结构，
   理解路径 `/tmp/a.txt` 如何被拆成"挂载点 + 剩余路径"；
3. 思考题：为什么 `/dev/null`（空设备）也要单独开一个进程？
   有没有更省的办法？（提示：`nulld` 极简，
   但微内核宁可多一个进程也要保持"设备=独立服务"的一致性。）

## 10.8 本章小结

- 存储三层：块设备（扇区）→ 文件系统（inode/目录）→ VFS（路径）；
- SD 卡驱动就是按手册操作控制器寄存器；
- ext2 用 inode + 目录组织文件；内核只在启动阶段读它（加载配置和 init）；
- 运行期文件操作全部是应用 → `vfsd` → 具体文件系统进程的 IPC 链；
- 用更短内容覆盖文件需要真正的截断：`O_TRUNC` 要转发到 `sdfsd`，
  `ftruncate` 重写保留前缀，SFTP 要处理 `ATTR_SIZE`（OpenSSH `scp`
  通过 `FSETSTAT` 发），并且 inode/间接块/日志缓存在截断与 unlink 后
  保持一致；
- `vfsd` 的每任务 fd 状态放在按 pid 索引的槽位表里（O(1) 查找）；
  128 项的 fd 数组在首次 open / fork 继承时惰性分配，槽位回收时释放；
- 设备也是文件，每个 `/dev/*` 背后是一个驱动进程。

下一章：系统是如何把这些服务按正确顺序拉起来的——init 与启动脚本。
