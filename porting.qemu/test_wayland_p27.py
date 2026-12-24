"""P27 Files, real QMP pointer and keyboard input, disposable guest and readback."""
from pathlib import Path
import subprocess
import tempfile
import time

from test_desktop import W, H, qmp
from test_wayland_native import boot_image, guest_home
from test_wayland_p17_keys import Seat, arguments


def exercise(proc, work, _, timeout):
    seat = Seat(proc, work, timeout)
    seat.wait(r'P15_FRAME epoch=\d+ overlay=8 ', seat.key('alt','spc'))
    for c in 'files':
        seat.key(c)
    seat.wait('P11_READY key=files ', seat.key('ret'))
    x, y = map(int, seat.wait(r'P14_COMMIT app=8 x=(\d+) y=(\d+) w=2552 h=1080'))
    time.sleep(.45)

    def tap(a,b,twice=False):
        qmp(proc,'input-send-event',events=[
            dict(type='abs',data=dict(axis=axis,value=round(pos*32767/size)))
            for axis,pos,size in [('x',x+a*2,W),('y',y+b*2,H)]])
        time.sleep(.06)
        for _ in range(2 if twice else 1):
            for down in [True,False]:
                qmp(proc,'input-send-event',events=[dict(type='btn',data=dict(button='left',down=down))])
                time.sleep(.068)
        time.sleep(.33)
        seat.log()

    def pixels():
        path=work/'files.ppm'
        qmp(proc,'screendump',filename=str(path),format='ppm')
        data=path.read_bytes().split(b'\n',3)[3]
        if len(data)!=W*H*3:
            raise RuntimeError('Unexpected resolution')
        return b''.join(data[3*(row*W+460):3*(row*W+990)] for row in range(340,700))

    seat.shot('home')
    tap(500,93,True)
    seat.shot('list')
    original=pixels()
    tap(1100,34)
    seat.shot('grid')
    if pixels()==original:
        raise RuntimeError('Grid not displayed')
    tap(1100,34)
    if pixels()!=original:
        raise RuntimeError('List not restored')
    tap(830,34)
    for ch in 'beta':
        seat.key(ch)
    seat.shot('search')
    if pixels()==original:
        raise RuntimeError('No search filtering')
    tap(1050,34)
    if pixels()!=original:
        raise RuntimeError('Could not clear search')
    tap(1148,34)
    tap(490,143)
    tap(490,193)
    seat.shot('multi')
    tap(1244,512)
    seat.shot('menu')
    tap(544,226)
    tap(490,93,True)
    tap(1196,34)
    time.sleep(.5)
    seat.shot('pasted')
    tap(490,143)
    tap(1244,512)
    tap(732,177)
    seat.shot('properties')
    seat.key('esc')
    tap(1244,512)
    tap(732,276)
    seat.shot('confirmation')
    tap(546,335)
    seat.shot('cancelled')
    tap(1244,512)
    tap(732,276)
    tap(732,335)
    time.sleep(.5)
    seat.shot('deleted')
    tap(490,93)
    tap(1244,512)
    tap(544,276)
    tap(557,197)
    seat.key('ctrl','a')
    for ch in 'delta':
        seat.key(ch)
    seat.shot('rename')
    seat.key('ret')
    time.sleep(.65)
    seat.shot('finished')
    if seat.log().count('P11_START key=files\n')!=1:
        raise RuntimeError('Files restarted')


if __name__=='__main__':
    args=arguments()
    with tempfile.TemporaryDirectory() as tmp:
        work=Path(tmp)
        disk=work/'wayland.img'
        subprocess.run(['mke2fs','-q','-F','-t','ext3','-b','4096','-I','128','-d',
                        args.root.resolve(),disk,'512M'],check=True)
        owner=guest_home(args.root,disk,install=True)
        prefix='/home/misa/000p27'
        body={'alpha':'alpha 中'.encode(),'beta':'beta 🐾'.encode()}
        commands=[f'mkdir {prefix}',f'mkdir {prefix}/archive']
        for name,data in body.items():
            (work/name).write_bytes(data)
            commands.append(f'write {work/name} {prefix}/{name}')
        for path in [prefix,prefix+'/archive',prefix+'/alpha',prefix+'/beta']:
            for key in ('uid','gid'):
                commands.append(f'set_inode_field {path} {key} {owner[key]}')
        subprocess.run(['debugfs','-w','-f','-',disk],input='\n'.join(commands)+'\n',
                       text=True,stdout=subprocess.DEVNULL,check=True)
        boot_image(args,work,exercise,disk,snapshot=False)
        for path,name in [('alpha','alpha'),('beta','beta'),('archive/delta','alpha')]:
            if subprocess.check_output(['debugfs','-R',f'cat {prefix}/{path}',disk])!=body[name]:
                raise RuntimeError(f'Readback mismatch {path}')
        result=subprocess.check_output(['debugfs','-R',f'ls -p {prefix}/archive',disk],text=True)
        if '/alpha/' in result or '/beta/' in result or '/delta/' not in result:
            raise RuntimeError('Copy, rename or delete failed')
        print('PASS P27 list and grid, double click, search, multiple selection, copy, rename and confirmed deletion')
