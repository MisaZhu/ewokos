"""Exercise the selected NSH session on an unmodified guest image snapshot."""
import argparse
import json
from pathlib import Path
import re
import tempfile
import time

from test_desktop import W, H, click, move, qmp
from test_wayland_native import PORT, boot_image
from system.wayland_publish import P11_ENTRIES

DOCK = {'notes': -35, 'calc': 35, 'palette': 105}
APPS = "notes calc counter palette gallery gomoku activity files terminal settings images editor calendar network browser media desktop".split()


def trial(proc, work, _, timeout):
    if 'QMP' not in json.loads(proc.stdout.readline()):
        raise RuntimeError('No QMP greeting')
    qmp(proc, 'qmp_capabilities')
    serial = work / 'serial.log'
    offset = 0

    def log():
        text = serial.read_text(errors='replace')[offset:]
        if proc.poll() is not None or re.search(
            r'panic|P11_FALLBACK|NSH_WL_DISCONNECT|SHELL_(EXEC|FORK)_FAIL|EWWAYD_(REJECT|CONNECTION_LIMIT)|WL_NATIVE_FAILED|'
            r'P11_CACHE .*failed=1|(?:Syntax|Reference|Type)Error:|NSH_WL_(FAIL|ERROR)', text):
            raise RuntimeError(text[-1400:])
        return text

    def wait(pattern):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            match = re.search(pattern, log())
            if match:
                return match.groups()
            time.sleep(.05)
        raise TimeoutError(pattern)

    def pixels(x, y, w, h):
        target = work / 'screen.ppm'
        qmp(proc, 'screendump', filename=str(target), format='ppm')
        magic, dims, maxval, rgb = target.read_bytes().split(b'\n', 3)
        if (magic, dims, maxval, len(rgb)) != (b'P6', b'2560 1440', b'255', W*H*3):
            raise RuntimeError('Unexpected guest framebuffer')
        if x < 0 or y < 0 or x+w > W or y+h > H or min(w,h) <= 0:
            raise RuntimeError('Window outside desktop')
        return b''.join(rgb[3*(row*W+x):3*(row*W+x+w)] for row in range(y,y+h))

    wait('SHELL_READY 2560x1440')
    for key in args.apps:
        if f'P11_ENTRY {APPS.index(key)} org.ewokos.{key}' not in log():
            raise RuntimeError(f'{key} missing from P11 launcher')
    for key in args.apps:
        idx = APPS.index(key)
        offset += len(log())
        began = time.monotonic()
        if key == 'desktop':
            click(proc, (W-72,20))
        elif key in DOCK:
            click(proc, (W//2+DOCK[key], H-50))
        else:
            click(proc, (94,20))
            wait('SHELL_MENU 1')
            click(proc, (262 if idx < 13 else 52,490))
            wait('SHELL_PAGE ' + ('2' if idx < 13 else '3'))
            click(proc, (128,114+54*((idx-7)%6)))
        wait(fr'P11_START key={key}\b')
        hits, misses, load = wait(fr'P11_CACHE key={key} hits=(\d+) misses=(\d+) load_ms=(\d+) failed=0')
        if int(hits) < 1 or int(misses):
            raise RuntimeError(f'{key} did not use all compiled modules')
        ready, canvas = wait(fr'P11_READY key={key} ms=(\d+) canvas=(\d+)')
        js, objects = wait(fr'P11_JS key={key} event=first bytes=(\d+) objects=(\d+)')
        mapped = f'SHELL_WINDOW {idx} 1 '
        x,y,w,h = map(int, wait(mapped + r'(\d+) (\d+) (\d+) (\d+)'))
        if min(int(js), int(objects), int(canvas)) <= 0:
            raise RuntimeError('Invalid resource measurements')
        before = pixels(x,y,w,h)
        # Uniform fills, crash pages and native fallback are not a pass.
        if len(set(before[i:i+3] for i in range(0,len(before),3))) < 8:
            raise RuntimeError(f'{key} empty content')
        qmp(proc, 'screendump', filename=str(work / (key+'.png')), format='png')
        def check_action(label, target, region, minimum=30):
            # Compare a content region away from the button and focus ring.
            move(proc, 16, 48)
            left, top, width, height = region
            initial = pixels(x+left, y+top, width, height)
            click(proc, (x+target[0], y+target[1]))
            move(proc, 16, 48)
            changed = pixels(x+left, y+top, width, height)
            qmp(proc, 'screendump', filename=str(work / (key+'-'+label+'.png')), format='png')
            if sum(a!=b for a,b in zip(initial,changed)) < minimum:
                raise RuntimeError(f'{key} {label} produced no content change')

        if key == 'network':
            check_action('rescan', (w-45,66), (10,166,320,55))
            wait('ONLINE_SCAN 0')  # The guest has no wireless device.
        elif key == 'browser':
            check_action('guide', (65,170), (15,101,375,49))
            check_action('back', (32,66), (15,101,375,49))
            wait(r'ONLINE_PAGE 6[\s\S]*ONLINE_PAGE 4[\s\S]*ONLINE_PAGE 6')
        elif key == 'media':
            video = (w//2-100,h//2-45,200,90)
            check_action('play', (164,h-32), video, 2000)
            check_action('sound', (140,114), video, 2000)
            wait('ONLINE_AUDIO_READY 240000 48000')
            check_action('sample', (40,114), video, 2000)
        elif key == 'palette':
            check_action('copy', (31,60), (8,h-31,w-16,24))
        elif key in ('calc', 'calendar', 'notes'):
            # Compare content after moving the pointer away. A cursor movement
            # alone must never count as a successful application interaction.
            move(proc, 16, 48)
            initial = pixels(x,y,w,h)
            target = {'calc':(48,136), 'calendar':(26,66), 'notes':(45,65)}[key]
            click(proc, (x+target[0],y+target[1]))
            move(proc, 16,48)
            after = pixels(x,y,w,h)
            if sum(a!=b for a,b in zip(initial,after)) < 30:
                raise RuntimeError(f'{key} no visible response')
        if key in DOCK:
            click(proc, (W//2+DOCK[key], H-50))
        click(proc, (x+w-12,y-12))
        wait(f'SHELL_WINDOW {idx} 0 ')
        submitted, partial, retries = wait(fr'P11_RENDER key={key} submitted=(\d+) partial=(\d+) retries=(\d+)')
        wait('NSH_WL_CLOSE status=0')
        if int(submitted)<1 or log().count(mapped)!=1 or log().count('P11_START key='+key)!=1:
            raise RuntimeError(f'{key} missing frame or duplicate instance')
        record = dict(key=key, ready_ms=int(ready), load_ms=int(load), hits=int(hits),
                      canvas=int(canvas), js_bytes=int(js), objects=int(objects), submitted=int(submitted),
                      partial=int(partial), retries=int(retries), cycle_s=round(time.monotonic()-began,3))
        with (args.output / 'measurements.jsonl').open('a') as f:
            print(json.dumps(record), file=f)
        print('PASS', record, flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--kernel', type=Path, default=PORT / 'kernel/kernel8.img')
    parser.add_argument('--image', type=Path, default=PORT / 'system/root_aarch64_wayland.img')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--apps', nargs='+', choices=P11_ENTRIES, default=P11_ENTRIES)
    parser.add_argument('--hvf', action='store_true')
    parser.add_argument('--timeout', type=int, default=90)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    (args.output / 'measurements.jsonl').write_text('')
    with tempfile.TemporaryDirectory() as tmp:
        boot_image(args, Path(tmp), trial, args.image)
