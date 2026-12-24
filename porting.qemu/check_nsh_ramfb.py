"""Independent QMP-to-ramfb cross-check. Do not use these runs for timing.

Pause only these diagnostic guests. Compare every visible RGB pixel, including
cursor and decorations, against the physical page in the publication mailbox.
Keep the standard interaction assertions. The normal benchmark is unchanged.
"""
import argparse
import hashlib
import json
import mmap
from pathlib import Path
import struct
import time
from unittest.mock import patch

import test_nsh_gallery_all as gallery
from nsh_ramfb import BASE, W, H


def compare(proc, work, name, index):
    dest = work / "check.ppm"
    gallery.qmp(proc, "stop")
    try:
        if gallery.qmp(proc, "query-status")["running"]:
            raise RuntimeError("QEMU did not pause")
        gallery.qmp(proc, "screendump", filename=str(dest), format="ppm")
        with (work / "ram").open("rb") as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as ram:
            mailbox = proc.ramfb.addr
            seq, = struct.unpack_from("<I", ram, mailbox)
            n, us, physical = struct.unpack_from("<III", ram, mailbox+4+12*((seq-1)%256))
            if not seq or seq != n or not BASE <= physical <= BASE+len(ram)-4*W*H:
                raise RuntimeError("invalid ramfb mailbox")
            bgrx = ram[physical-BASE:physical-BASE+4*W*H]
    finally:
        gallery.qmp(proc, "cont")
    with dest.open("rb") as stream:
        if (stream.readline().strip(),stream.readline().split(),stream.readline().strip()) != (
                b"P6",[str(W).encode(),str(H).encode()],b"255"):
            raise RuntimeError("unexpected PPM format")
        ppm = stream.read()
    if len(ppm) != 3*W*H:
        raise RuntimeError("short screendump")
    rgb = bytearray(len(ppm))
    for c in range(3):
        rgb[c::3] = bgrx[2-c::4]
    x,y,w,h = proc.ramfb.bounds
    def crop(data, stride):
        return b"".join(data[(i*W+x)*stride:(i*W+x+w)*stride] for i in range(y,y+h))

    def mismatch(a,b):
        if a == b:
            return 0
        return sum(a[j:j+3] != b[j:j+3] for j in range(0,len(a),3))

    return dict(name=name,index=index,sequence=n,guest_us=us,page=hex(physical),
                qmp_sha256=hashlib.sha256(ppm).hexdigest(),ramfb_sha256=hashlib.sha256(rgb).hexdigest(),
                pixels=W*H,mismatch=mismatch(ppm,rgb),bounds=[x,y,w,h],
                roi_pixels=w*h,roi_mismatch=mismatch(crop(ppm,3),crop(rgb,3)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pages",nargs="+",default=["Switch","Animations"])
    parser.add_argument("--output",type=Path,required=True)
    parser.add_argument("--memory",type=int,default=1024)
    parser.add_argument("--timeout",type=int,default=120)
    parser.add_argument("--samples",type=int,default=4)
    parser.add_argument("--hvf",action="store_true")
    parser.set_defaults(interact=True,xwin=True,work_counts=False,ramfb=True,jobs=1,settle=1)
    args = parser.parse_args()
    if args.samples < 1:
        parser.error("samples must be positive")
    args.output.mkdir(parents=True,exist_ok=True)
    capture = gallery.capture
    rows = []
    with (args.output/"crosscheck.jsonl").open("w") as stream:
        def checked(proc, work, name):
            result = capture(proc,work,name)
            for i in range(args.samples):
                time.sleep(.067)
                row = compare(proc,work,name,i)
                rows.append(row)
                print(json.dumps(row),file=stream,flush=True)
            return result
        # The separate process is intentionally limited to one guest at a time.
        with patch.object(gallery,"capture",checked):
            failed = gallery.run(args)
    misses = [r for r in rows if r["mismatch"]]
    unique = len({r["qmp_sha256"] for r in rows})
    print(f"{len(rows)} comparisons, {unique} distinct frames, {len(misses)} mismatches")
    return int(bool(failed or misses or len(rows) != 2*args.samples*len(args.pages)))


if __name__ == "__main__":
    raise SystemExit(main())
