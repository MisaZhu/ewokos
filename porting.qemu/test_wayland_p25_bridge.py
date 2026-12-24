"""P25 authenticated preference round trips and rejection of unrelated sockets."""
from pathlib import Path
import shutil
import subprocess
import tempfile

from test_wayland_native import PORT, boot, boot_image
from test_wayland_p17_keys import Seat, arguments


def prepare(work, root):
    source = PORT.parent/'system/xwin/apps/ewwayd/tests/p25-guest.c'
    sdk = PORT.parent/'system/build_aarch64/virt'
    obj = work/'guest.o'
    subprocess.run(['aarch64-none-elf-gcc', '-march=armv8-a', '-mno-outline-atomics',
                    '-O2', '-std=c99', '-D__ewokos__=1', '-Wall', '-Wextra', '-Werror',
                    '-I', sdk/'include', '-c', source, '-o', obj], check=True)
    subprocess.run(['aarch64-none-elf-ld', '-Ttext=100', obj, '-o', root/'bin/wlsession',
                    '-L', sdk/'lib', '-lsocket', '--start-group', '-lewoksys', '-lc',
                    '-lgloss', '-lopenlibm', '--end-group'], check=True)
    # Test code is appended to the temporary image only. Final action is
    # a harmless, logged keyboard-hide acknowledgement reached after all checks.
    with (root/'apps/nsh/res/p11/settings.tsx').open('a') as out:
        out.write("""
function verifySettingsBridge(){
  const api=globalThis.nativeDaily;
  function check(value){
    if(!value)throw new Error("P25 bridge mismatch");
  }
  const s=api("prefs");
  if(!s){setTimeout(verifySettingsBridge,150);return;}
  check(s.width===2560 && s.height===1440 && s.spaces>=1 && s.workspace===1);
  check(s.apps.some(x=>x.key==="settings" && x.running && x.available));
  const terminal=s.keys.find(x=>x.key==="terminal");
  check(terminal && terminal.defaultBinding==="Alt+Enter");
  const id=String(terminal.id);
  if(s.clock===0){
    check(!api("pref","spaces","11") && !api("pref","clock","2"));
    check(!api("shortcut",id,"Alt+E") && !api("shortcut",id,"Super+L"));
    check(api("shortcut",id,"None") && api("shortcut",id,"Alt+U"));
    check(api("pref","reload","0"));
    check(api("prefs").keys.find(x=>x.key==="terminal").binding==="Alt+U");
    check(api("pref","ime","1") && api("pref","clock","1"));
    check(api("prefs").ime===1 && api("prefs").clock===1);
  } else {
    check(s.clock===1 && s.ime===1 && terminal.binding==="Alt+U");
    check(api("shortcut",id,terminal.defaultBinding));
    check(api("pref","ime","0") && api("pref","clock","0"));
  }
  check(api("pref","keyboard","0"));
}
setTimeout(verifySettingsBridge,800);
""")


def scenario(proc, work, _, timeout):
    seat = Seat(proc, work, timeout)
    seat.wait('P25_DENIED_OK|P25_FAIL')
    if 'P25_FAIL' in seat.log():
        raise RuntimeError('Settings capability check failed')
    restored = work.name == 'restart'
    seat.wait(f'P25_PREF action=2 value={0 if restored else 1} ok=1')
    seat.wait('P25_PREF action=4 value=0 ok=1')
    if not restored:
        seat.wait('P25_PREF action=21 value=14 ok=0')
        seat.wait('P25_PREF action=20 value=0 ok=1')
    seat.shot('bridge')
    print('PASS P25 unrelated sockets denied,',
          'preferences and keymap restored after reboot' if restored else 'preference readback and conflict checks')


if __name__ == '__main__':
    args = arguments()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.root, work/'root')
        prepare(work, args.root)
        boot(args, work, scenario)
        restart = work/'restart'
        restart.mkdir()
        args.output /= 'restart'
        boot_image(args, restart, scenario, work/'wayland.img')
