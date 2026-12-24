"""Optional host-side sampler for a virt ramfb build with NSH_MAILBOX.

Only reads surfaces after successful fw_cfg submission. The clock used for
latency is host monotonic from issuing QMP input to seeing a new published
page (including poll delay). Display cadence is from the guest mailbox.
No claim of a physical monitor vsync or of causality on autonomous scenes.
"""
import json
import mmap
import re
import struct
import threading
import time
import zlib

BASE = 0x40000000
W, H = 2560, 1440


def configure(cmd, work, log, args):
    if args.ramfb:
        cmd[2] += ",memory-backend=ram"
        cmd += ["-object", f"memory-backend-file,id=ram,size={args.memory}M,share=on,mem-path={work}/ram",
                "-trace", "displaysurface_create_from", "-trace", "displaysurface_free",
                "-trace", "file=" + str(log.with_suffix(".surface"))]


def now():
    return time.monotonic_ns() // 1000


class Sampler:
    def __init__(self, proc, work, log, bounds):
        match = re.search(r"NSH_MAILBOX (?:0x)?([a-fA-F0-9]+)", log.read_text(errors="replace"))
        if not match:
            raise RuntimeError("Missing NSH_MAILBOX; use a diagnostic virt fbdisplayd")
        self.addr = int(match[1],16) - BASE
        self.path = log.with_suffix(".ramfb.json")
        with (work / "ram").open("rb") as f:
            self.mem = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
        self.bounds = bounds
        self.events = []
        self.frames = []
        self.points = [(1280,720)]
        self.stop = threading.Event()
        self.worker = threading.Thread(target=self.run,daemon=True)
        self.worker.start()
        proc.ramfb = self

    def input(self, name, arguments):
        if name == "send-key":
            kind = "key"
        elif name == "input-send-event":
            ev = arguments["events"]
            data = ev[0]["data"]
            kind = ev[0]["type"]
            if kind == "abs":
                self.points.append(tuple(round(e["data"]["value"]*size/32767)
                                      for e,size in zip(ev,(W,H))))
                kind = "move"
            elif kind == "btn":
                kind = data["button"] + ("+" if data["down"] else "-")
        else:
            return
        if not self.stop.is_set():
            self.events.append((now(),kind))

    def run(self):
        try:
            prev = None
            pointer = 0
            last = 0
            x,y,w,h = self.bounds
            if x < 0 or y < 0 or x+w > W or y+h > H:
                raise RuntimeError("invalid ramfb crop")
            while not self.stop.is_set():
                seq, = struct.unpack_from("<I",self.mem,self.addr)
                if seq and seq != last:
                    stamp = now()
                    n,us,addr = struct.unpack_from("<III",self.mem,self.addr+4+12*((seq-1)%256))
                    if n != seq or not BASE <= addr <= BASE+len(self.mem)-4*W*H:
                        raise RuntimeError("invalid ramfb record")
                    # Exclude old and new pointer boxes only on pointer movement.
                    page = addr-BASE+4*(y*W+x)
                    raw = b"".join(self.mem[i:i+4*w] for i in range(page,page+4*W*h,4*W))
                    changed = prev is not None and prev != raw
                    if changed and pointer != len(self.points):
                        a,b = bytearray(prev),bytearray(raw)
                        pointer = len(self.points)
                        for px,py in self.points[-2:]:
                            l,r = max(0,px-x-16),min(w,px-x+60)
                            if l >= r:
                                continue
                            for row in range(max(0,py-y-16),min(h,py-y+64)):
                                j,k = 4*(row*w+l),4*(row*w+r)
                                a[j:k] = b[j:k]
                        changed = a != b
                    self.frames.append((stamp,seq,us,hex(addr),changed,hex(zlib.crc32(raw))))
                    prev = raw
                    last = seq
                self.stop.wait(.00055)
        except Exception as e:
            self.failure = e

    def close(self):
        self.stop.set()
        self.worker.join()
        self.mem.close()

    def finish(self):
        self.close()
        if hasattr(self,'failure'):
            raise self.failure

        if len(self.frames) < 2 or not self.events:
            raise RuntimeError("missing ramfb frames or QMP events")
        data = dict(bounds=self.bounds,frames=self.frames,events=self.events,
                    end=now(), fields="host_us seq guest_us physical changed raw_crc32")
        self.path.write_text(json.dumps(data))
        return summarize(data)


def summarize(data):
    frames = data["frames"]
    events = data["events"]
    start = events[0][0]
    end = events[-2][0] if len(events)==241 and events[-1][1]=="left-" else data["end"]
    visible = [f for f in frames if f[4]]
    action = [f for f in visible if start <= f[0] <= end]
    deltas = [b[2]-a[2] for a,b in zip(action,action[1:])]
    missed = frames[-1][1]-frames[0][1]+1-len(frames)
    response = []
    for i,(at,kind) in enumerate(events):
        until = events[i+1][0] if i+1 < len(events) else end
        delay = next((f[0]-at for f in visible if at <= f[0] < until),None)
        response.append([kind,delay])
    return dict(frames=len(action),window_us=end-start,changed_fps=round(len(action)*1e6/(end-start),2),
                published=sum(start<=f[0]<=end for f in frames),missed=missed,
                autonomous=sum(start-500000 <= f[0] < start for f in visible),
                median_gap_us=sorted(deltas)[len(deltas)//2] if deltas else None,
                response_us=response)


def motion(proc, work, log):
    """A 2-second triangle-wave title drag. Measure only the window's
    left edge, far from the pointer and the app's actual content."""
    from test_desktop import qmp, controls
    def title():
        path = work / "title.ppm"
        qmp(proc,"screendump",filename=str(path),format="ppm")
        return controls(path.read_bytes().split(b"\n",3)[3])

    origin = title()
    if not origin:
        return {"error":"missing focused title"}
    x,y = origin
    def move(dx):
        qmp(proc, "input-send-event", events=[
            {"type":"abs","data":{"axis":axis,"value":round(pos*32767/size)}}
            for axis,pos,size in (("x",x+360+dx,W),("y",y,H))])
    def button(down):
        qmp(proc,"input-send-event",events=[{"type":"btn","data":{"button":"left","down":down}}])
    move(0)
    time.sleep(.2)
    button(True)
    time.sleep(.15)
    sampler = Sampler(proc,work,log,(x-255,y-9,370,112))
    sampler.path = log.with_suffix(".drag.json")
    try:
        time.sleep(.03)
        start = now()
        for i in range(1,241):
            # Keep the input clock independent of guest output cadence.
            target = start + i*1000000//120
            remain = target-now()
            if remain > 0:
                time.sleep(remain/1e6)
            move(i*2 if i<=40 else 80-abs((i+20)%120-60)*4)
        time.sleep(.10)
        button(False)
        time.sleep(.35)
        result = sampler.finish()
        end = title()
        result.update(origin=origin, final=end)
        if not end or abs(end[0]-origin[0])<45:
            result["error"] = "drag did not move window"
        return result
    finally:
        sampler.close()
