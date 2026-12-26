# 11 启动流程：init 与 shell

> 语言: [English](11-init.md) | **中文**
>
> 本章目标：从内核加载第一个进程开始，完整看懂用户态是如何
> 一层层建立起来的，理解 `.rd` 启动脚本，直到你面前出现命令行提示符。

## 11.1 第一个用户进程：/sbin/init

回顾第 10 章：内核启动末尾调用 `load_init_proc()`，
直接从 SD 卡读取 `/sbin/init` 的 ELF 并创建进程。这个进程有几个特殊性：

- **pid = 0**（EwokOS 的第一个进程编号从 0 开始）；
- **uid = 0**（root：由内核加载，拥有最高信任；init 只拒绝 uid > 0 的进程）；
- 它是所有进程的祖先，负责收留孤儿进程（第 07 章）。

看 [init.c](../../system/basic/sys/init/init.c) 的 `main`：

```c
int main(int argc, char** argv) {
    if(((int16_t)getuid()) > 0) {    // 不是 root？拒绝运行
        klog("process 'init' can only loaded with root!\n");
        return -1;
    }
    if(getpid() != 0)                // 不是 0 号？说明是核心空闲进程
        idle();

    run_before_vfs("/sbin/core");    // ① 名字服务 + 系统协调
    run_before_vfs("/sbin/vfsd");    // ② 虚拟文件系统

    if(bsp_init_has_bootfs()) {      // ③ 带 boot 镜像的平台：
        start_bootfs();              //    先挂 boot 镜像（sdfsd -b /）
        run_init("/etc/init.ramfs.rd"); //    早期 profile
        select_rootfs(...);          //    按策略选 SD/USB/NVMe 根文件系统
        run_before_vfs_sync("/sbin/switchroot"); // boot 镜像移到 /boot，切根
    } else {
        run_before_vfs("/sbin/sdfsd"); // ③' 经典路径：SD 卡直接作根
    }

    if(access("/etc/cap.json", R_OK) == 0) {
        cap_policy_load(...); cap_policy_install();
        switch_sys(1, 1);            // ④ 有能力策略：降权到 sys 用户跑脚本
    } else {
        switch_sys(0, 0);            //    无策略：以 root 跑脚本
    }
    while(true)
        usleep(100000);              // init 永不退出
}
```

（节选省略了 bootnet 恢复、USB 热挂载等分支；`rootfs=self` 时直接在 boot RAMFS
里跑完整 UI，不切根。）

注意 ①② 的执行时机：此时**持久根文件系统的 VFS 还不存在**（vfsd 自己就是被加载
的对象之一），所以 core、vfsd 不能用“从文件加载”的方式启动，而是用 `run_before_vfs`：

```c
static int run_before_vfs(const char* cmd) {
    int pid = fork();
    if(pid == 0) {
        exec_from_storage(prog, cmd, -1); // read_fs 读 ELF → 拷进 shm → SYS_EXEC_ELF
        exit(-1);
    }
    return ipc_wait_ready(pid);  // 父进程等服务真正就绪
}
```

`exec_from_storage`（init.c 内的静态函数）用 `read_fs` 直接从启动存储（SD 卡 / ramdisk）
读 ELF，拷进共享内存后走 `SYS_EXEC_ELF` 加载，绕开了尚不存在的 VFS 挂载表。
这是典型的"鸡生蛋"解法：文件系统服务自己得用非常规手段先启动。

## 11.2 启动脚本：/etc/init.rd

根文件系统就位后，`init` 转入正常流程 `switch_sys`——先 `setuid/setgid` 切换运行
身份（有能力策略时降权到 uid=1 的 sys 用户，否则保持 root），再按顺序执行
`/etc/init0.rd` ~ `/etc/init7.rd`（存在才执行），最后执行 `/etc/init.rd`：

```c
static void switch_sys(int32_t u_id, int32_t g_id) {
    char initfile[32];
    uint8_t i = 0;

    setuid(u_id);   // 先降权，再跑脚本
    setgid(g_id);

    while(i < 8) {
        snprintf(initfile, 31, "/etc/init%d.rd", i);
        if(run_init(initfile) != 0)
            break;
        i++;
    }
    run_init("/etc/init.rd");
}
// run_init 内部:  fork() + proc_exec("/bin/shell <initfile>")
```

也就是说：**启动脚本是由 shell 解释执行的**。

### `.rd` 脚本语法

以树莓派的基础版启动脚本
[etc/basic/init.rd](../../hardwares/raspix/system/etc/basic/init.rd) 为例：

```sh
@/bin/ipcserv /drivers/raspix/uartd  /dev/tty0   # 串口驱动（终端）
@/bin/ipcserv /drivers/raspix/cpud   /dev/cpu    # CPU 信息驱动
@set_stdio /dev/tty0                              # 标准输入输出接到串口

@/bin/ipcserv /drivers/timerd                    # 定时器设备
@/bin/ipcserv /drivers/piped      /dev/pipe0     # 管道
@/bin/ipcserv /drivers/ramfsd     /tmp           # 内存文件系统
@/bin/ipcserv /drivers/nulld      /dev/null

@/bin/ipcserv /sbin/sessiond                     # 会话管理
@/bin/bgrun /bin/session -r -t /dev/tty0         # 启动终端会话 → 出现提示符！
```

`@` 开头是 shell 的特殊指令：

| 指令 | 作用 |
|------|------|
| `@/bin/ipcserv <程序> [挂载点]` | 以后台服务方式启动程序（可注册到 core） |
| `@/bin/bgrun <命令>` | 后台运行 |
| `@set_stdio <设备>` | 切换标准输入输出设备 |
| `@export VAR=值` | 设置环境变量（如 `TZ` 时区） |
| `@echo ...` | 打印 |

完整版系统（带图形）的脚本在
[etc/xwin/init.rd](../../hardwares/raspix/system/etc/xwin/init.rd)，
里面会依次启动显示驱动、字体、开机画面（splash）、X 服务器……
每条 `@/bin/splash -m "..." -p xx` 就是开机进度条更新一次。

> 配置文件体系小结：内核配置是 `/etc/kernel/kernel.conf`（简单键值对），
> 各服务用 JSON 配置（如 `/etc/console.json`），启动编排用 `.rd` 脚本。
> 三者都是"谁用谁读"，没有集中的配置管理器。
>
> 内核的任务容量由唯一的 `max_task_num` 配置项决定（钳制在 256–4096）；
> 任务表、vsyscall 的 `proc_info[]` 窗口、用户态 pid/tid 表都按它定大小。
> 旧的 `max_proc_num` / `max_task_per_proc` 两项已废除（第 07 章）。

## 11.3 会话与 shell：提示符是怎么出现的

启动脚本最后一行 `/bin/session -r -t /dev/tty0` 启动了一个终端会话：

```
session ──► 打开 /dev/tty0（串口设备文件，背后是 uartd 进程）
    │
    └──► fork + exec /bin/shell
              │
              └──► 死循环：读一行 → 解析 → fork+exec 执行命令 → 等待 → 打印提示符
```

`shell`（[system/basic/bin/shell/](../../system/basic/bin/shell/)）
就是你在提示符后面交互的程序。它做的事情每个 Unix 老手都熟悉：

1. 从标准输入读一行；
2. 解析命令与参数（支持 `|` 管道、`<`/`>`/`>>` 重定向及可选 fd 前缀如
   `2>`、`N>&M` 复制，`;` 命令分段、`&` 后台）；
3. `fork()` 子进程，`exec()` 目标程序；
4. 没有 `&` 就 `waitpid` 等子进程结束；
5. 打印下一个提示符。

其中管道用 `/dev/pipe0`（piped 进程）实现，重定向就是
`open` 一个文件然后替换标准输入输出——全部建立在第 09、10 章的机制上。
重定向语法在 `fork` 前从命令串中切出，并在子进程 `exec` 前应用：`>`
以 `O_TRUNC` 打开、`>>` 以 `O_APPEND`、`<` 以 `O_RDONLY`，`N>&M` 用
`dup2` 复制描述符。解析器遇到空白或下一个 shell 操作符就结束目标
文件名，因此 `echo hi > out.txt 2>&1` 会把 stdout 和 stderr 都重定向，
而不是把行尾整段当成文件名。

## 11.4 完整启动时序图

把本章与前面章节串起来：

```
内核启动完成
  │
  ├─ load_init_proc(): 从 SD 卡读 /sbin/init，创建进程0（uid 0）
  ▼
init(pid 0):
  ├─ run_before_vfs /sbin/core    （名字服务）
  ├─ run_before_vfs /sbin/vfsd    （VFS 挂载表建立）
  ├─ 根文件系统就位：
  │     ├─ boot 镜像平台：sdfsd -b 挂 boot 镜像 → init.ramfs.rd
  │     │    → 按策略选 SD/USB/NVMe 根 → switchroot（boot 镜像移到 /boot）
  │     └─ 经典平台：sdfsd 直接挂载 /（SD 卡文件系统）
  ├─ 有 /etc/cap.json：装能力策略，switch_sys(1,1) 降权到 sys 用户
  │   无策略：switch_sys(0,0) 以 root 运行
  ├─ shell 执行 /etc/init0.rd ... /etc/init.rd
  │     ├─ uartd      → /dev/tty0
  │     ├─ timerd     → /dev/timer
  │     ├─ ramfsd     → /tmp
  │     ├─ logd       → /dev/log
  │     ├─ （图形目标还有）displayd / fontd / xserverd ...
  │     └─ session → shell
  ▼
提示符出现，等待你的命令
```

## 11.5 跟着做：改造你的启动脚本

一个很有成就感的实验——修改启动流程：

```bash
> cd hardwares/raspix/system/etc/basic
> 编辑 init.rd，加一行：
  @echo Hello from my init script!
> cd hardwares/raspix/system
> make && make sd          # 重新构建并打包镜像
> make run
```

你将看到自己写的文字出现在启动日志中。
这就是"配置系统启动行为"的全部过程——不需要改一行 C 代码。

## 11.6 动手练习

1. 启动后运行 `ps`，按启动顺序核对每个进程与 11.4 的时序图；
2. 修改 `init.rd`：把 `timerd` 注释掉，观察系统会发生什么
   （提示：`sleep`、`ps` 的时间统计会受影响）；
3. 阅读 [shell 源码目录](../../system/basic/bin/shell/)，
   找到"解析管道符 `|`"的代码段。

## 11.7 本章小结

- `init`（pid 0）是唯一的"内核直接加载"进程，之后它负责拉起一切；
- VFS 就绪前，核心服务用 `exec_from_storage` 直接从启动存储加载；
- 启动编排由 `/etc/init*.rd` 脚本完成，经 shell 解释，`@` 前缀是指令；
- `session + shell` 把串口变成你面前的命令行。

下一章：不再只是启动别人的程序——写一个属于你自己的命令。
