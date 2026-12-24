# Gomoku Native

Open **GomokuNative** in Applications or run `/apps/GomokuNative/GomokuNative`.
The gold board icon distinguishes this standalone C++ game from the green
`gomoku` entry. Both games can be installed together. The native version uses
[Widget++ Tailwind utilities](../../libs/widget++/README.md) and requires
only its executable and `res/icon.png` in the application folder.

Black moves first. Click or tap a grid intersection to play. Five or more
stones in a row win in any direction. Choose Easy, Medium or Hard during a
game. Choose White to let the computer open. Confirm a restart to change
sides midgame. Hint marks a suggested move and Undo takes you back to your
previous turn, even while the computer is thinking.

## Build and verify

For a prepared AArch64 EwokOS development environment, run these commands
from the repository root. Add `NSH=yes` to the X build to include both games.

```sh
make -C porting.qemu/kernel QEMU_MEM=1024
make -C porting.qemu/system x -j1
python3 porting.qemu/test_gomoku.py --native --output /tmp/gomoku-native
```

The test removes NSH and the original game from the disposable guest copy
before startup. It checks four turns, difficulty selection, undo, hint and
restart. Native mode also verifies playing White in a maximized window. Use `--rootfs PATH` to test a prepared root filesystem.

For the host rules and AI tests, run these commands in this directory.

```sh
c++ -std=c++14 Game.cc tests/game.cc -o /tmp/gomoku-rules
/tmp/gomoku-rules
```
