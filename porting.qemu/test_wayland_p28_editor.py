"""Use an isolated project in a disposable ext3 image. Verify the resulting bytes."""
from pathlib import Path
import subprocess
import tempfile
import time

from test_desktop import W, H, click, qmp
from test_wayland_native import boot_image, guest_home
from test_wayland_p17_keys import Seat, arguments


def exercise(proc, work, _, timeout):
    s = Seat(proc, work, timeout)
    s.wait('P11_READY key=editor ', s.key('alt', 'e'))
    x, y = map(int, s.wait(r'P14_COMMIT app=12 x=(\d+) y=(\d+) w=2552 h=1080'))

    def tap(a, b):
        start = len(s.log())
        click(proc, (x+2*a, y+2*b))
        time.sleep(.35)
        return start

    def code():
        time.sleep(.3)
        dest = work/'code.ppm'
        qmp(proc, 'screendump', filename=str(dest), format='ppm')
        rgb = dest.read_bytes().split(b'\n', 3)[3]
        if len(rgb) != 3*W*H:
            raise RuntimeError('Guest resolution changed')
        return b''.join(rgb[3*(j*W+x+490):3*(j*W+x+1160)] for j in range(y+122,y+209))

    def type_text(text):
        for c in text:
            s.key(c)

    time.sleep(.5)
    tap(85,118)
    tap(85,162)
    tap(537,73)
    s.key('home')
    s.shot('source')
    original = code()
    s.key('ctrl','f')
    tap(393,74)
    type_text('abc')
    s.key('ret')
    tap(393,122)
    type_text('xyz')
    s.shot('match')
    tap(1241,122)
    tap(1248,74)
    tap(537,73)
    s.key('home')
    updated = code()
    s.shot('replacement')
    if original == updated:
        raise RuntimeError('No visual replacement')
    s.key('ctrl','z')
    s.key('home')
    s.shot('undo')
    # Marking an earlier selection can alter the active logical line, so
    # compare the file at the same explicit insertion point every time.
    tap(537,73)
    s.key('home')
    if code() != original:
        raise RuntimeError('Undo did not restore the original content')
    s.key('ctrl','shift','z')
    tap(537,73)
    s.key('home')
    if code() != updated:
        raise RuntimeError('Redo did not restore replacements')
    s.key('tab')
    s.shot('indent')
    if 'DAILY_SAVED' in s.log():
        raise RuntimeError('Auto-save should be off by default')
    s.wait('DAILY_SAVED verified=1',s.key('ctrl','s'))
    tap(1248,26)
    s.shot('menu')
    start = tap(526,411)  # sixth action row, measured from the client origin
    tap(527,72)
    s.key('end')
    s.key('z')
    s.wait('DAILY_SAVED verified=1',start)
    s.shot('saved')
    s.wait('P18_TAB active=1',tap(960,26))
    tap(571,73)
    type_text('draft')
    time.sleep(1.6)
    s.key('ctrl','w')
    s.shot('discard')
    tap(829,202)
    s.shot('kept')
    if s.log().count('DAILY_SAVED verified=1')!=2 or s.log().count('P11_START key=editor\n')!=1:
        raise RuntimeError('Unexpected save or editor restart')
    if 'P18_TAB active=0' in s.log()[start:]:
        raise RuntimeError('Draft closed without confirmation')


if __name__=='__main__':
    args=arguments()
    with tempfile.TemporaryDirectory() as tmp:
        work=Path(tmp)
        disk=work/'wayland.img'
        subprocess.run(['mke2fs','-q','-F','-t','ext3','-b','4096','-I','128','-d',
                        args.root.resolve(),disk,'512M'],check=True)
        owner=guest_home(args.root,disk,install=True)
        project='/home/misa/000editor'
        path=project+'/demo.js'
        src=work/'demo.js'
        src.write_bytes(b'const abc = 42;\n// abc')
        commands=[f'mkdir {project}',f'write {src} {path}']
        for target in (project,path):
            for key in ('uid','gid'):
                commands.append(f'set_inode_field {target} {key} {owner[key]}')
        subprocess.run(['debugfs','-w','-f','-',disk],input='\n'.join(commands)+'\n',
                       text=True,stdout=subprocess.DEVNULL,check=True)
        boot_image(args,work,exercise,disk,snapshot=False)
        if subprocess.check_output(['debugfs','-R',f'cat {path}',disk])!=b'  const xyz = 42;z\n// xyz':
            raise RuntimeError('Replacement, indentation or auto-save missing from disk')
        print('PASS P28 project tree, find, replace all, undo, redo, indent, save, auto-save and unnamed draft')
