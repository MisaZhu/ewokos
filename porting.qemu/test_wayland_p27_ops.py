"""P27 Files operations on an isolated, disposable ext3 image."""
from pathlib import Path
import shutil
import subprocess
import tempfile

from test_wayland_native import boot
from test_wayland_p17_keys import Seat, arguments


def exercise(proc, work, _, timeout):
    s = Seat(proc, work, timeout)
    s.wait(r'P15_FRAME epoch=\d+ overlay=8 ', s.key('alt', 'spc'))
    for c in 'files':
        s.key(c)
    s.wait('P11_READY key=files ', s.key('ret'))
    # Only the injected check can select slot 5 in this new Files instance.
    s.wait('P18_TAB active=5')
    s.shot('passed')
    s.log()


def prepare(root):
    # Inject only into the temporary app, retaining the real QuickJS binding.
    with (root/'apps/nsh/res/p11/files.tsx').open('a') as out:
        out.write(r"""
function verifyFileJobs(){
  const api=globalThis.nativeFiles, doc=globalThis.nativeDaily;
  const home=doc("home"), root=home+"/ops27", src=root+"/src", dst=root+"/dest";
  function check(ok,why){
    if(!ok)throw new Error("P27: "+why);
  }
  function run(op,a,b=""){
    let r=api(op,a,b), last=0, ticks=0;
    while(r.ok&&!r.done){
      check(r.progress>=last&&r.progress<=100&&++ticks<128,op+" progress");
      last=r.progress;
      r=api("step");
    }
    check(r.ok&&r.done&&r.progress===100,op+" "+r.error);
    return r;
  }
  function missing(a){return !api("stat",a).ok;}
  check(home==="/home/misa"&&missing(root),"isolated home");
  check(!api("delete",home).ok&&!api("create","/tmp/ops27").ok,"home boundary");
  run("mkdir",root);
  check(!api("create",root+"/../outside").ok&&!api("create",root+"/./outside").ok,
        "no traversal");
  run("mkdir",src);
  run("mkdir",src+"/sub");
  run("create",src+"/empty");
  check(!api("create",src+"/empty").ok,"exclusive create");
  const text="abc中".repeat(9000), name=src+"/sub/data";
  doc("blank");
  check(doc("save",name,text)===true,"write fixture");
  const info=api("stat",name);
  check(info.ok&&!info.dir&&info.size===54000&&info.uid===api("stat",root).uid,"properties");
  check(!api("copy",src,src+"/sub/loop").ok,"cycle");
  const cancel=root+"/partial";
  let r=api("copy",name,cancel);
  check(r.ok&&!r.done,"start");
  check(!api("delete",name).ok,"serialized");
  r=api("step");
  r=api("step");
  check(r.ok&&!r.done&&r.bytes===32768&&r.total===54000,"progress");
  check(!api("cancel").ok&&missing(cancel)&&!missing(name),"cancel rollback");
  const c=run("copy",src,dst);
  check(c.bytes===54000&&doc("read",dst+"/sub/data")===text,"readback");
  check(!api("move",src,dst).ok&&!api("rename",name,dst+"/empty").ok,"no overwrite");
  run("rename",dst+"/sub/data",dst+"/sub/renamed");
  run("move",dst,root+"/moved");
  check(missing(dst)&&doc("read",root+"/moved/sub/renamed")===text,"verified move");
  run("delete",src);
  check(missing(src)&&missing(name),"recursive removal");
  doc("tab","5");
}
setTimeout(verifyFileJobs,800);
""")


if __name__ == '__main__':
    args = arguments()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.root.resolve(), work/'root')
        prepare(args.root)
        boot(args, work, exercise)
        disk = work/'wayland.img'
        data = subprocess.check_output(['debugfs', '-R', 'cat /home/misa/ops27/moved/sub/renamed', disk])
        if data != ('abc中'*9000).encode():
            raise RuntimeError('Persisted file differs')
        names = subprocess.check_output(['debugfs', '-R', 'ls -p /home/misa/ops27', disk], text=True)
        if '/moved/' not in names or any('/'+n+'/' in names for n in ('src','dest','partial')):
            raise RuntimeError('Incomplete cleanup after copy, move or deletion: '+names)
        print('PASS P27 home boundary, metadata, create, copy, progress, cancellation, collision, rename, move, delete and ext3 readback')
