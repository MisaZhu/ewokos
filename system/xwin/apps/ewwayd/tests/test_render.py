"""Exercise two separated damage rectangles on a trace-enabled guest compositor."""
import argparse
import json
from pathlib import Path
import shutil
import sys
import tempfile
import time
from p5_report import parse


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("probe",type=Path)
    p.add_argument("--repo",type=Path,default=Path(__file__).resolve().parents[5])
    p.add_argument("--compositor",type=Path)
    p.add_argument("--output",type=Path)
    p.add_argument("--fault",action="store_true")
    p.add_argument("--full",action="store_true")
    p.add_argument("--hvf",action="store_true")
    p.add_argument("--timeout",type=int,default=120)
    args=p.parse_args()
    port=args.repo.resolve()/"porting.qemu"
    sys.path.insert(0,str(port))
    import test_desktop as desktop

    def scenario(proc,work,terminal,timeout):
        if "QMP" not in json.loads(proc.stdout.readline()):
            raise RuntimeError("Missing QMP greeting")
        desktop.qmp(proc,"qmp_capabilities")
        deadline=time.monotonic()+timeout
        serial=work/"serial.log"
        shot=work/"frame.ppm"
        for phase in range(7):
            if phase:
                desktop.qmp(proc,"send-key",keys=[{"type":"qcode","data":"a"}])
            while True:
                log=serial.read_text(errors="replace")
                if time.monotonic()>deadline or "P5_DRAW_FAIL" in log or "EWWAYD_REJECT" in log:
                    raise RuntimeError(f"frame {phase} failed")
                if f"P5_DRAWN step={phase+1}\n" in log:
                    break
                time.sleep(.15)
            desktop.qmp(proc,"screendump",filename=str(shot),format="ppm")
            _,dims,_,data=shot.read_bytes().split(b"\n",3)
            w,h=map(int,dims.split())
            left,top=w//2-418,h//2-162
            a,b=bytes.fromhex("ef603a"),bytes.fromhex("3075fa")
            if phase%2:
                a,b=b,a
            base=bytes.fromhex("293041")
            row=base*10+a*50+base*220+bytes.fromhex("39cb74")*40+base*220+b*50+base*10
            for y in range(100,150):
                start=((top+y)*w+left)*3
                if data[start:start+1800]!=row:
                    raise RuntimeError(f"pixel mismatch frame={phase} row={y}")
            if not phase:
                continue
            block=log.split(f"P5_DRAWN step={phase}\n")[-1].split(f"P5_DRAWN step={phase+1}\n")[0]
            _,frames,_,_=parse(block,"probe")
            expected=600*300*4 if args.full else 20000
            if sum(f["copy"] for f in frames)!=expected or any(f["alloc"] for f in frames):
                raise RuntimeError(f"unexpected snapshot costs: {frames}")
            if not frames or frames[-1]["status"]!="ok":
                raise RuntimeError("callback arrived before successful display")
            if args.fault and phase==1:
                if frames[0]["status"]!="failed" or frames[-1].get("output_px")!=w*h:
                    raise RuntimeError("expected failed flush and full retry")
            elif not args.full and (frames[-1].get("output_px")!=5000 or frames[-1]["rects"]!=2):
                raise RuntimeError(f"expected two 50x50 rectangles: {frames}")
        print("PASS initial frame, six swaps, stable center, copy/alloc/output counters",
              "full" if args.full else "partial", "retry" if args.fault else "")

    with tempfile.TemporaryDirectory() as name:
        work=Path(name)
        args.kernel=port/"kernel/kernel8.img"
        args.root=shutil.copytree(port/"system/build_aarch64_wayland",work/"root")
        exe=args.root/"apps/ewwayd/ewwayd"
        real=exe.with_name("ewwayd-real")
        exe.rename(real)
        if args.compositor:
            shutil.copy2(args.compositor,real)
        shutil.copy2(args.probe,exe)
        desktop.run(args,work,scenario)


if __name__=="__main__":
    main()
