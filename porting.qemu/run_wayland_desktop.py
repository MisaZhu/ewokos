"""Run the published Desktop 2 image offline with a disposable disk overlay."""
import argparse
from pathlib import Path
import subprocess
import tempfile
import time

PORT = Path(__file__).resolve().parent


def launch(args, work):
    kernel = args.kernel.resolve(strict=True)
    image = args.image.resolve(strict=True)
    if not kernel.is_file() or not image.is_file():
        raise ValueError('Expected regular kernel and image files')
    serial = work/'serial.log'
    accel, cpu = ('hvf', 'host') if args.hvf else ('tcg', 'max')
    # snapshot=on gives each QEMU process its own temporary COW overlay.
    # No monitor, commit path, network, audio or listening ports.
    cmd = [
        'qemu-system-aarch64', '-M', f'virt,highmem=on,gic-version=3,accel={accel}',
        '-cpu', cpu, '-m', '1024', '-smp', '4', '-monitor', 'none',
        '-serial', 'file:'+str(serial), '-device', 'ramfb', '-kernel', kernel,
        '-drive', 'file='+str(image).replace(',', ',,')+',format=raw,if=none,id=blk0,snapshot=on',
        '-device', 'virtio-blk-device,drive=blk0', '-nic', 'none',
        '-device', 'virtio-tablet-device', '-device', 'virtio-keyboard-device',
    ]
    if args.headless:
        cmd += ['-display', 'none']
    print('Temporary desktop. All guest changes are discarded on exit.', flush=True)
    print('Session log:', serial, flush=True)
    with subprocess.Popen(cmd, stdin=subprocess.DEVNULL) as proc:
        try:
            if not args.headless:
                return proc.wait()
            deadline = time.monotonic()+args.timeout
            while time.monotonic() < deadline:
                log = serial.read_text(errors='replace') if serial.exists() else ''
                if proc.poll() is not None or any(m in log for m in (
                        'panic', 'WL_SESSION_FAILED', 'WL_NATIVE_FAILED', 'P15_RESTART', 'P15_NATIVE')):
                    raise RuntimeError('Desktop startup failed\n'+log[-1600:])
                if all(m in log for m in ('WL_NATIVE uid=100 xdev=absent', 'P23_CHROME ',
                                          'SHELL_READY ', 'P15_READY modules=255 ', 'P15_FRAME ')):
                    print('PASS independent Desktop 2 Shell startup and resident frame')
                    return 0
                time.sleep(.1)
            raise TimeoutError('Desktop startup timed out\n'+log[-1600:])
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--kernel', type=Path, default=PORT/'kernel/kernel8.img')
    parser.add_argument('--image', type=Path, default=PORT/'system/root_aarch64_wayland.img')
    parser.add_argument('--hvf', action='store_true', help='Apple Silicon virtualization (default TCG)')
    parser.add_argument('--headless', action='store_true', help='Check startup without a window, then exit')
    parser.add_argument('--timeout', type=int, default=120, help='Headless timeout in seconds')
    with tempfile.TemporaryDirectory(prefix='ew-desktop-') as directory:
        try:
            raise SystemExit(launch(parser.parse_args(), Path(directory)))
        except KeyboardInterrupt:
            raise SystemExit(130)
