# P10 图形试点

[P5 测试](Wayland-P5.md) 中，600×300 窗口交换两块 50×50 区域后，稳定帧快照复制从 720,000 字节降至 20,000 字节。对这类小损伤，额外共享段搬运与同步 IPC 可能抵消收益，保留 CPU 局部复制。这组数据衡量快照复制，不是 GPU 性能或硬件提交阈值。场景对不透明窗口逐行复制，透明窗口按预乘 ARGB 合成。选 1:1 不透明 Blit 做板端试点，避免缩放采样和混合舍入差异。暂无真机收益数据，不据此更改默认渲染路径。

## 桌面合成

默认保持标量 CPU。构建 ewwayd 加 `EW_P10_NEON=yes` 可在小端 AArch64 上用 NEON 每次合成八个像素，保留标量尾部和其他架构的标量路径。宿主在 ewwayd 目录分别带和不带 `-DEW_P10_NEON` 执行 `cc -O2 -fsanitize=address,undefined tests/p10-blend.c -o /tmp/wlblend && /tmp/wlblend`。覆盖 256³ 种单通道组合、饱和、非对齐起点和短行。

GK 下 `test_p4.py --p10` 对应 /home/misa/wlp10。可加 `--reuse-p9` 只在 P10 放合成器。wlnsh、palette、daily、online 在 P10 不齐时优先整组复用完整 P9，内置应用始终由 P10 启动。壁纸按 P10、P9、P8 查找。部署前另行校验二进制，路径检查不验证文件内容。

## 独立 G2D 对照

8gen3 BSP 的 bsp_g2d_version 为 690，时钟可能未上报。g2dd 的 blit 对齐区可调用 adreno_2d_copy，拒绝时可能由服务内部 CPU 执行。故仅凭版本、时钟或成功返回都不能认定提交给 GPU。服务接受 ARGB8888 连续共享段，普通 Wayland 快照与显示缓冲没有已核实的导入和显式 Fence 交接协议。禁止把私有内容复制到该试点的公共共享段。直接扫描、客户端缓冲导入、桌面 GPU 提交均关闭。

1. 使用 GK 相同 SDK 与 make 参数指定目标 `p10-blit`，产物 `aarch64/wlblit` 单独运行，不随桌面启动。只在已授权且已有可用 g2dd 的测试环境中运行。测试程序不启动服务、不改变电源配置。
2. 在无其他 Blit 提交时运行 `wlblit cpu`，记录输出 cpu.log。记录 `devcmd /dev/g2d ops` 到 before.log，运行 `wlblit g2d` 记录 g2d.log，再记录 ops 到 after.log。两组均使用相同 1024×512 非缓存共享段，共占像素内存 4 MiB，32 次逐帧改变图案、清空目标、单独计时复制并在返回后逐字节比对。服务计时含 IPC。无版本或版本不匹配拒绝测试；提交后遇到任意错误或回复不完整时独立进程隔离保留缓冲，硬件复位前勿终止或回收，桌面继续用 CPU。正常退出时 shmdt 释放本进程引用，内核在最后引用和设备固定计数均归零时释放，服务端映射缓存可能延迟回收。
3. 宿主运行 `python3 tests/p10_blit.py cpu.log g2d.log before.log after.log`。需要 32 次后端成功，无 CPU 补做、拒绝、错误或其他请求干扰。报告中位与 P95 差异。可加 `--mw CPU毫瓦 G2D毫瓦 --rss-kib CPU常驻KiB G2D常驻KiB` 录入同条件外接功率计与进程采样，两组应固定背光、供电与负载，调换顺序复测。缺值为 null，像素内存不代表常驻内存。计数器为全局值，必须独占测试窗口。
4. 试点只能核对合成图案及服务开销。进入桌面前还需私有缓冲导入、故障后所有权回收、完整桌面逐帧一致性和持续收益证据。

## QEMU 拒绝路径回归

在已构建 virt Wayland 镜像和 SDK 的源码根目录运行以下命令。需要 AArch64 交叉工具、QEMU、mke2fs 和 debugfs。

```sh
python3 system/xwin/apps/ewwayd/tests/test_p10_blit.py \
    --sdk system/build_aarch64/virt --port porting.qemu
```

测试只在临时根目录将合成器替换为探针，复用 wlblit.c，将输出重定向到串口。TCG 实测 uid=100，CPU 模式 32 次逐字节比对均通过，virt 未报告 690，G2D 模式返回 2 并报告 CPU 回退。宿主另用合成日志验证统计差值，并确认服务内部 CPU 回放、少一条采样、一次像素不一致均被拒绝。以上不构成 GPU 提交或性能证据。
