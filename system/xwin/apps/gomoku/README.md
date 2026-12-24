# 五子棋

在 EwokOS 的 Applications 中打开 `gomoku`，或在 xterm 中运行 `/apps/gomoku/gomoku`。默认中级，你执黑先行。点击棋盘交叉点落子。15 路自由规则下，横、竖或斜向连续五子或更多即胜，无禁手。

- 低级从评分靠前的落点中随机选择，中级按攻防评分选点，高级还会预判对手应手和双重威胁。三档都会优先取胜和阻挡直接威胁，可在对局中切换。
- 点击「Hint」查看绿色推荐点。红点标记最新一手，终局高亮获胜棋子。
- 「Undo」退回到你上次落子前。电脑思考时也可悔棋。选「White」由电脑开局。对局中换色或点击「New game」后，选择「Restart」确认重开。

## 构建与测试

按 [Native Shell 构建说明](../nsh/README.md) 准备 AArch64 工具链、子模块与 Rust 目标。在仓库根目录运行以下命令。

```sh
make -C porting.qemu/kernel QEMU_MEM=1024
make -C porting.qemu/system x NSH=yes -j1
node system/xwin/apps/gomoku/tests/engine.js
node system/xwin/apps/gomoku/tests/game.js
python3 porting.qemu/test_gomoku.py --output /tmp/gomoku-test
```

应用依赖同一版本的 `/apps/nsh`。界面使用 nsh-xwin、Canvas 和 nsh 支持的 Tailwind 工具类，直接加载 TSX，无需浏览器或前端打包。更新时将 `res` 下的 TSX 和 TS 文件一并部署，关闭并重新打开应用即可。
