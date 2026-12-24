"""Desktop 2 reader and network controls on an isolated guestfwd network."""
from pathlib import Path
import tempfile
import time

from test_desktop import W, H, click, qmp
from test_wayland_native import boot
from test_wayland_p17_keys import Seat, arguments
from test_wayland_http import PAGES


def exercise(proc, work, _, timeout):
    s = Seat(proc, work, timeout)

    def launch(name, app):
        s.wait(r'P15_FRAME epoch=\d+ overlay=8 ', s.key('alt', 'spc'))
        for key in name:
            s.key(key)
        start = s.key('ret')
        s.wait(f'P11_READY key={name} ', start)
        x, y = map(int, s.wait(fr'P14_COMMIT app={app} x=(\d+) y=(\d+) w=2552 h=1080', start))
        time.sleep(.45)
        return x, y

    def tap(dx, dy):
        start = len(s.log())
        click(proc, (x+2*dx, y+2*dy))
        time.sleep(.4)
        return start

    def address(url):
        s.key('ctrl', 'l')
        for char in url:
            s.key(*{':': ('shift', 'semicolon'), '/': ('slash',), '.': ('dot',)}.get(char, (char,)))
        return s.key('ret')

    def pixels(top, bottom):
        path = work/'client.ppm'
        qmp(proc, 'screendump', filename=str(path), format='ppm')
        data = path.read_bytes().split(b'\n', 3)[3]
        if len(data) != W*H*3:
            raise RuntimeError('Unexpected resolution')
        return b''.join(data[3*(row*W+x):3*(row*W+x+1550)] for row in range(y+2*top, y+2*bottom))

    def http(path, start):
        s.wait(f'ONLINE_HTTP_OK {len(PAGES[path])}\n', start)
        time.sleep(.4)

    x, y = launch('browser', 15)
    s.wait('ONLINE_PAGE 6\n')
    s.shot('home')
    address_a = 'http://10.0.2.100/a'
    http(b'/a', address(address_a))
    s.shot('link')
    link = pixels(62, 220)
    http(b'/b', tap(400, 108))
    s.shot('article')
    if pixels(62, 220) == link:
        raise RuntimeError('Link did not change article')
    http(b'/a', tap(30, 30))
    http(b'/b', tap(78, 30))
    http(b'/b', s.key('ctrl', 'r'))
    article = pixels(62, 220)
    address('https://x')
    s.shot('unavailable')
    if pixels(62, 220) == article:
        raise RuntimeError('Missing error panel')
    http(b'/b', tap(30, 30))
    s.wait('P14_SPACE space=2 move=0', s.key('alt', '2'))
    x, y = launch('network', 14)
    s.shot('adapter')
    before = pixels(494, 539)
    s.wait('ONLINE_SCAN 0', tap(1210, 40))
    s.shot('rescan')
    if pixels(494, 539) == before:
        raise RuntimeError('No rescan feedback')
    s.wait('ONLINE_SCAN 0', s.key('ctrl', 'r'))
    if address_a in s.log() or 'https://x' in s.log():
        raise RuntimeError('Raw address in serial log')
    print('PASS reader HTTP, link, history, reload, HTTPS fallback, missing Wi-Fi, button and keyboard rescan')


if __name__ == '__main__':
    args = arguments()
    args.http_fixture = True
    with tempfile.TemporaryDirectory() as tmp:
        boot(args, Path(tmp), exercise)
