"""P26 terminal, private QEMU image, raw PTYs and actual framebuffer pixels."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

from test_desktop import W, H, button, click, move, qmp
from test_wayland_native import PORT, boot
from test_wayland_p17_keys import Seat, arguments


def build(work):
    sdk = PORT.parent/'system/build_aarch64/virt'
    source = PORT.parent/'system/xwin/apps/nsh/tests/p26-vt.c'
    obj = work/'vt.o'
    subprocess.run(['aarch64-none-elf-gcc', '-march=armv8-a', '-mno-outline-atomics',
                    '-O2', '-std=c99', '-D__ewokos__=1', '-Wall', '-Wextra', '-Werror',
                    '-I', sdk/'include', '-c', source, '-o', obj], check=True)
    subprocess.run(['aarch64-none-elf-ld', '-Ttext=100', obj, '-o', work/'root/bin/pt',
                    '-L', sdk/'lib', '-lsocket', '--start-group', '-lewoksys', '-lc',
                    '-lgloss', '-lopenlibm', '--end-group'], check=True)


def exercise(proc, work, _, timeout):
    s = Seat(proc, work, timeout)
    s.wait('P11_READY key=terminal ', s.key('alt', 'ret'))
    s.wait('P14_COMMIT app=9 x=4 y=184 w=2552 h=1080')
    size = 'P18_PTY rows=21 cols=126 verified=1 slot='
    s.wait(size+'0')
    time.sleep(.55)
    move(proc, 2250, 1280)

    def cells():
        time.sleep(.4)
        path = work/'frame.ppm'
        qmp(proc, 'screendump', filename=str(path), format='ppm')
        pixels = path.read_bytes().split(b'\n', 3)[3]
        if len(pixels) != 3*W*H:
            raise RuntimeError('Unexpected framebuffer dimensions')
        return b''.join(pixels[3*(row*W+20):3*(row*W+300)] for row in range(292, 424))

    def start_program():
        s.wait('P26_VT ready', s.key('ret'))
        frame = cells()
        if frame.count(bytes.fromhex('245c9c')) < 300 or frame.count(bytes.fromhex('b66020')) < 600:
            raise RuntimeError('Missing ANSI backgrounds')
        # First scanline of row two must span exactly four cells, A + 中 + B.
        row = frame[44*280*3:45*280*3]
        if row[:80*3] != bytes.fromhex('b66020')*80 or row[80*3:81*3] == bytes.fromhex('b66020'):
            raise RuntimeError('Incorrect width of mixed Chinese and ASCII')
        # E and w in EwokOS have different cap heights but the same baseline.
        def bottom(col):
            return max(y for y in range(88, 132)
                       if any(frame[3*(280*y+col*20):3*(280*y+col*20+20)][i] > 120
                              for i in range(1, 60, 3)))
        if abs(bottom(0)-bottom(1)) > 1:
            raise RuntimeError('Uppercase and lowercase glyphs have different baselines')
        return frame

    # No initial click or submit field. Run a real process from keyboard focus.
    s.key('p')
    s.key('t')
    original = start_program()
    s.shot('vt')
    s.key('pgup')
    if cells() == original:
        raise RuntimeError('No history')
    s.shot('history')
    s.key('pgdn')
    if cells() != original:
        raise RuntimeError('History did not return to live grid')
    move(proc, 24, 308)
    button(proc, True)
    move(proc, 51, 308)
    button(proc, False)
    move(proc, 2250, 1280)
    if cells() == original:
        raise RuntimeError('Selection not visible')
    s.shot('selection')
    s.key('ctrl', 'shift', 'c')
    s.wait(size+'1', s.key('ctrl', 'shift', 't'))
    time.sleep(.6)
    # Run the two selected characters as the probe name in another PTY.
    s.key('ctrl', 'shift', 'v')
    time.sleep(.4)
    start_program()
    s.shot('tabs')
    s.wait('P26_VT arrow', s.key('up'))
    s.wait('P26_PTY closed slot=1', s.key('ctrl', 'shift', 'w'))
    time.sleep(.35)
    s.wait('P26_VT arrow', s.key('up'))
    s.wait('P18_PTY rows=19 cols=105 verified=1 slot=0', s.key('ctrl', 'equal'))
    s.shot('zoom')
    s.wait(size+'0', s.key('ctrl', '0'))
    click(proc, (2412, 230))
    s.shot('actions')
    click(proc, (1750, 522))
    if bytes.fromhex('245c9c') in cells():
        raise RuntimeError('Private mode still displays old text')
    s.shot('hidden')
    click(proc, (2412, 230))
    click(proc, (1750, 522))
    s.key('pgup')
    if bytes.fromhex('245c9c') in cells():
        raise RuntimeError('Old screen leaked after leaving private mode')
    s.shot('cleared')
    if s.log().count('P11_START key=terminal\n') != 1:
        raise RuntimeError('Expected one terminal process')
    print('PASS P26 raw input, ANSI, CJK cells, scrollback, drag copy, two PTYs, arrows, zoom and privacy')


if __name__ == '__main__':
    args = arguments()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.root, work/'root')
        build(work)
        boot(args, work, exercise)
