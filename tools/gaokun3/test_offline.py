"""No device access. Exercise both directions with the deployed images in memory."""
import flash as d
import sys
from pathlib import Path

folder=Path(sys.argv[1])
a,b=d.images(folder)
gpt=(folder/"source.img").read_bytes()[:34*d.BLOCK]
secondary=(folder/"tail.img").read_bytes()[-33*d.BLOCK:]

class Mock:
    def __init__(self):
        self.buf=bytearray(a)
        self.writes=0
        self.history=[]
        self.fail=self.corrupt=0
        self.bad_gpt=False
    def guard(self): pass
    def flush(self): pass
    def read(self,lba,n):
        if (lba,n)==(0,34):return b'bad' if self.bad_gpt else gpt
        if (lba,n)==(d.SIZE-33,33):return secondary
        off=(lba-d.ESP)*512
        assert 0<=off<off+n*512<=d.SPAN
        return bytes(self.buf[off:off+n*512])
    def write(self,lba,data):
        assert 0<len(data)<=d.STEP and len(data)%512==0
        end=lba+len(data)//512
        assert d.ESP<=lba<end<=d.ROOT or d.ROOT<=lba<end<=d.ROOT+d.SECTORS
        off=(lba-d.ESP)*512
        self.buf[off:off+len(data)]=data
        self.writes+=1
        self.history.append((off,len(data)))
        if self.writes==self.fail:raise OSError("mock unplug")
        if self.writes==self.corrupt:self.buf[off]^=1

io=Mock()
plan=list(d.full_plan())
assert len(plan)==4608 and sum(n for _,n in plan)==576*1024**2
assert sorted(plan)==[(off,d.STEP) for off in range(0,d.SPAN,d.STEP)]
assert plan[0][0]==d.LENGTH*d.BLOCK and plan[4096][0]==0
try:d.update(io,a,b,plan[:-1])
except RuntimeError as e:assert "full partition plan" in str(e) and not io.writes
else:raise AssertionError()
print("Plan",len(plan),"ranges",sum(n//512 for _,n in plan),"sectors")
io.bad_gpt=True
try:d.update(io,a,b,plan)
except RuntimeError as e:assert "GPT mismatch" in str(e) and not io.writes
else:raise AssertionError()
io.bad_gpt=False
for err in ("fail","corrupt"):
    setattr(io,err,io.writes+min(3,len(plan)))
    try:d.update(io,a,b,plan)
    except RuntimeError as e:assert "已回退" in str(e) and io.buf==a
    else:raise AssertionError()
for src,dst in ((a,b),(b,a),(a,a)):
    io.history.clear()
    d.update(io,src,dst,plan)
    assert io.buf==dst and io.history==plan
io.buf[0]^=1
n=io.writes
try:d.update(io,a,b,plan)
except RuntimeError as e:assert "unexpected USB contents" in str(e) and io.writes==n
else:raise AssertionError()
print("PASS: GPT refusal, write error and corruption rollback, upgrade, restore, identical rewrite and source drift refusal")

def validate_metadata():
    name = "disk42"
    disk = dict(DeviceIdentifier=name, WholeDisk=True, Internal=False, RemovableMedia=True,
                VirtualOrPhysical="Physical", BusProtocol="USB", Content="GUID_partition_scheme",
                TotalSize=d.SIZE*d.BLOCK, DeviceBlockSize=d.BLOCK, Writable=True)
    parts = [dict(DeviceIdentifier=f"{name}s{i}", ParentWholeDisk=name, DiskUUID=guid,
                  PartitionMapPartitionOffset=start*d.BLOCK, TotalSize=size*d.BLOCK,
                  DeviceBlockSize=d.BLOCK) for i, (guid, start, size) in enumerate(d.PARTS, 1)]
    records = [disk, *parts]
    d.validate(name, records, "", True)
    cases = [(0, "Internal", True), (0, "RemovableMedia", False), (0, "BusProtocol", "NVMe"),
             (0, "TotalSize", 0), (0, "Writable", False), (0, "VirtualOrPhysical", "Virtual"),
             (1, "DiskUUID", ""), (2, "DiskUUID", ""), (2, "Mounted", True),
             (1, "TotalSize", 0), (2, "PartitionMapPartitionOffset", 0)]
    for index, key, value in cases:
        bad = [r.copy() for r in records]
        bad[index][key] = value
        try:
            d.validate(name, bad, "", True)
        except RuntimeError:
            continue
        raise AssertionError((index, key, value))
    try:
        d.validate(name, records, "/dev/disk42s1 on /Volumes/T", True)
    except RuntimeError:
        return
    raise AssertionError("mounted volume allowed")


validate_metadata()
print("PASS simulated device identity, USB geometry, partition IDs and mount exclusion")
