# 35 VNC：远程显示、远程输入与无头运行

> 语言: [English](35-vnc.md) | **中文**
>
> 本章目标：弄清 EwokOS 如何通过 VNC（RFB 3.8）把桌面暴露到网络上、
> 如何配置，以及如何在**完全没有显示硬件**的设备上跑起完整的图形系统。
> 建议先读完 [第 13 章 图形系统](13-graphics.zh.md) 和
> [第 22 章 xserverd 合成器](22-xserverd-render.zh.md)。

## 35.1 架构：一个节点，三重身份

整个特性由两个驱动组成：

- [vncd](../../system/gui/drivers/vncd/vncd.c) 挂载 `/dev/vnc`，
  在同一个节点上扮演三重身份：
  1. **显示设备** —— 实现标准 libdisplay 契约（像素 shm、ctrl 块、
     `GET_INFO`/`GET_CTRL` fcntl、flush），几何尺寸取自 `/dev/disp0`。
     它*不是* displayman 显示器，而是一个镜像目标。
  2. **VNC 服务器** —— 专用 pthread 跑 RFB 3.8 accept/serve 循环，
     把镜像帧缓冲与上一帧按 32x32 tile 做差分，发送 Raw / Zlib / ZRLE
     更新。
  3. **输入设备** —— 远端指针/按键事件在同一节点上解码成 EwokOS 标准
     输入格式：`xmouse` 读 `mouse_evt_t`（8 字节），`xim_none` 通过
     keyb 读按住键快照（6 字节）。
- [vncdisplayd](../../system/gui/drivers/vncdisplayd/vncdisplayd.c)
  是可选的**无头显示驱动**：它像真正的 `fbdisplayd` 一样拥有
  `/dev/disp0`，但不驱动任何面板。显示 shm *就是*虚拟面板，flush 是
  空操作。

帧路径（见
[xserver_dev.c](../../system/xwin/drivers/xserverd/xserver_dev.c)）：

```
xwin 客户端 ──UPDATE──▶ xserverd ──flush──▶ /dev/disp0（真实面板 或 vncdisplayd）
                            │
                            └──镜像──▶ /dev/vnc（vncd）──RFB 3.8──▶ VNC 客户端
VNC 客户端 ──指针/按键──▶ vncd ──read()──▶ xmouse / xim_none ──▶ xserverd
```

xserverd 周期性探测 `/dev/vnc`；发现活着的 vncd 后，在真实面板 flush
的同时把每一帧已呈现的画面拷进 vncd 的像素 shm。vncd 再慢甚至死掉，
都不会拖住本地显示和输入。vncd 重启后，xserverd 通过进程 UUID 发现
新进程并自动重新挂接。

## 35.2 配置

### 分辨率：/etc/display.json

vncd 自己没有分辨率设置 —— 它采用 `/dev/disp0` 的模式，而后者由
libdisplayd 从 `/etc/display.json` 读取：

```json
{
    "width": 1280,
    "height": 720,
    "rotate": 0,
    "depth": 32,
    "zoom": 1,
    "logo": "/usr/system/images/logos/ewokos.png"
}
```

`width`/`height` 决定 VNC 桌面尺寸；`rotate` 在 90/270 时交换上报的
模式，与真实面板完全一致。使用 `vncdisplayd` 时像素画布恒为 ARGB32
（`depth` 键描述的是无头场景下不存在的物理面板格式，因此被忽略），
文件未写 `width`/`height` 时回退到编译内置的 1024x768。

### vncd 命令行

```
vncd [mnt_point] [-p port] [-P passwd | --no-auth] [-f fps] [--no-zlib]
```

| 选项 | 默认值 | 含义 |
|------|--------|------|
| `mnt_point` | `/dev/vnc` | 挂载的设备节点 |
| `-p port` | `5900` | TCP 监听端口（VNC 显示号 = 端口 − 5900） |
| `-P passwd` | `ewokos` | VNC DES 挑战密码 |
| `--no-auth` | 关 | 免认证接受客户端 |
| `-f fps` | `60` | 最大更新帧率，1–60 |
| `--no-zlib` | 关 | 禁用 Zlib/ZRLE，仅 Raw |

### init.rd 接线

远程输入需要在 `/dev/vnc` 上额外挂两个读者（init.rd 语法见
[第 11 章 启动流程](11-init.zh.md)）：

```
@/bin/ipcserv /drivers/virt/vncd /dev/vnc

#远程 VNC 输入：/dev/vnc 同时是鼠标 + 键盘设备
@/bin/bgrun /sbin/x/xmouse /dev/vnc
@/bin/bgrun /sbin/x/xim_none /dev/vnc
```

## 35.3 用法 A：镜像真实面板

保留板子正常的 `fbdisplayd`（或 `dsi_fbdisplayd`）挂在 `/dev/disp0`，
再加上面三行即可。本地面板和 VNC 客户端显示同一个桌面；远端鼠标键盘
操作同一个 X 会话。QEMU virt 镜像默认就是这样配置的
（[porting.qemu](../../porting.qemu/system/etc/xwin/init.rd)）。

## 35.4 用法 B：vncdisplayd 无头设备

在没有面板的设备上，把 init.rd 里的显示驱动行换掉：

```
@/bin/ipcserv /drivers/displaymand
@/bin/ipcserv /drivers/virt/vncdisplayd /dev/disp0
...
@/bin/ipcserv /drivers/virt/vncd /dev/vnc
```

其余一切不变。`vncdisplayd` 跑在 libdisplayd 上，displayman 注册、
`/etc/display.json` 解析、像素 shm + ctrl 块、splash 全都与真实显示
驱动一致；缺的只是扫描输出。它的 `flush`/`flush_rotate` 钩子是空操作
（像素本来就在显示 shm 里），`pointer`/`phy_base` 保持为 0，于是
libdisplayd 里所有 g2d 物理直写和非缓存拷贝路径全部自动关闭 ——
一次 flush 的像素搬运开销为零。和其他显示驱动一样，它接受
`-c <conf_file>` 和 `-i <display_index>` 参数。

用标准驱动构建命令即可为任意目标编译，例如：

```
make -C system/gui/drivers/vncdisplayd ARCH=aarch64 HW=virt
```

## 35.5 连接

用任意 VNC 客户端（TigerVNC、RealVNC、macOS 屏幕共享……）连接
`<设备IP>:5900`，输入密码（默认 `ewokos`）。

QEMU 用户态网络需要在宿主机转发端口：在 `-netdev user,...` 参数里加
`hostfwd=tcp:127.0.0.1:5901-:5900`，然后连接 `127.0.0.1:5901`。

注意：

- vncd **同时只服务一个客户端**。第二个客户端连入时，第一个席位被
  移交（`/dev/log` 里的 "new client connecting, handing over seat"）。
  一个始终不完成握手的连接会占住席位直到 ClientInit 超时 —— 如果新
  连接收不到 banner，等几秒重试即可。
- 诊断信息都在 `/dev/log`（`cat /dev/log`）：几何采用、客户端
  连接/断开、像素格式协商、发送失败等。

## 35.6 一个已验证的无头实例

无头路径已在 QEMU aarch64 virt 上验证 —— **不挂 ramfb、不挂任何
virtio-input 设备**，一台显示硬件为零的机器：

- `/etc/display.json` 配置 2560x1440；guest 日志显示
  `vncd: mirroring /dev/disp0 geometry 2560x1440` 与
  `xserverd: mirroring display to /dev/vnc (2560x1440)`。
- 宿主机 RFB 客户端收到 `ServerInit 2560x1440`，完整一帧画面里有
  完整桌面（状态栏、壁纸、dock）。
- 注入一个 RFB 指针事件后，光标移动到指定位置，第二次截帧确认。

## 35.7 小结

- `vncd` = 显示镜像 + RFB 3.8 服务器 + 远程输入，三合一挂在
  `/dev/vnc`；xserverd 把每一帧呈现的画面喂给它。
- 分辨率等设置来自 `/etc/display.json`（经 `/dev/disp0`）；vncd
  自身只配置端口、认证、帧率和编码。
- `vncdisplayd` 替换 `fbdisplayd` 即可把任何设备变成纯 VNC 无头
  机器 —— 配置不变、客户端不变、扫描输出硬件为零。