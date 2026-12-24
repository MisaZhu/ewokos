"""Exercise original NSH apps on a HiDPI P12 image."""
import argparse
import json
from pathlib import Path
import re
import tempfile
import time

from test_desktop import click, move, qmp
from test_wayland_native import PORT, boot_image


def check(proc, work, _, timeout):
    if 'QMP' not in json.loads(proc.stdout.readline()):
        raise RuntimeError('No QMP greeting')
    qmp(proc, 'qmp_capabilities')
    serial = work / 'serial.log'

    def wait(pattern):
        deadline = time.monotonic()+timeout
        while time.monotonic() < deadline:
            data=serial.read_text(errors='replace')
            if proc.poll() is not None or re.search(r'panic|NSH_WL_DISCONNECT|SHELL_(EXEC|FORK)_FAIL|(?:Syntax|Reference|Type)Error:|NSH_WL_(FAIL|ERROR)',data):
                raise RuntimeError('Client error')
            found=re.search(pattern,data)
            if found:
                return found.groups()
            time.sleep(.05)
        raise TimeoutError(pattern)

    wait('SHELL_READY 2560x1440')
    for idx,name in ((2,'counter'),(5,'gomoku'),(4,'gallery'),(6,'activity')):
        qmp(proc,'send-key',keys=[{'type':'qcode','data':f'f{idx+2}'}],**{'hold-time':60})
        x,y,w,h=map(int,wait(fr'SHELL_WINDOW {idx} 1 (\d+) (\d+) (\d+) (\d+)'))
        print(name,x,y,w,h,flush=True)
        if (w,h)!=({2:960,5:1680,4:1920,6:1920}[idx],1080):
            raise RuntimeError("Expected 200% backing store")
        time.sleep(.75)
        qmp(proc,'screendump',filename=str(work/(name+'.png')),format='png')
        point,region={
            2:((560,615),(400,310,160,145)),
            5:((610,540),(578,508,64,64)),
            4:((1800,470),(1750,442,86,55)),
            6:((950,52),(16,111,1770,40))
        }[idx]

        def sample():
            move(proc,16,110)
            image=work/'frame.ppm'
            qmp(proc,'screendump',filename=str(image),format='ppm')
            data=image.read_bytes().split(b'\n',3)[3]
            left,top,width,height=region
            return b''.join(data[3*(row*2560+x+left):3*(row*2560+x+left+width)]
                            for row in range(y+top,y+top+height))

        before=sample()
        click(proc,(x+point[0],y+point[1]))
        after=sample()
        qmp(proc,'screendump',filename=str(work/(name+'-after.png')),format='png')
        if sum(a!=b for a,b in zip(before,after))<200:
            raise RuntimeError(name+' did not respond')
        click(proc,(x+w-44,y-44))
        wait(fr'SHELL_WINDOW {idx} 0 ')
        print('PASS',name,flush=True)


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--image',type=Path,default=PORT/'system/root_aarch64_wayland.img')
    p.add_argument('--kernel',type=Path,default=PORT/'kernel/kernel8.img')
    p.add_argument('--hvf',action='store_true')
    p.add_argument('--output',type=Path,required=True)
    p.add_argument('--timeout',type=int,default=50)
    args=p.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        boot_image(args,Path(tmp),check,args.image)
