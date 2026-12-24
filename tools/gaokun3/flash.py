"""Gaokun3 paired EFI/root updater for a single known GPT and verified baseline."""
import fcntl
import hashlib
import os
from pathlib import Path
import plistlib
import re
import stat
import struct
import subprocess
import sys
import time

import errno
BLOCK, SIZE, ESP, LENGTH = 512, 122880000, 2048, 131072
PRIMARY = "0df0efc30571f4e313fd1b46486b1a6c9a3736686a40ded6d659d9079a61884b"
BACKUP = "d76f91c6b8577676e1e2d5a1df780f5707cc85a3becf6e46ab7f75700f3a8f15"
PARTS = [("FF380D90-F13D-4733-89FC-2BBF9917A2E9", ESP, LENGTH),
         ("E4EE6F47-A891-4612-BD18-DBE79978CAB3", 133120, 1048576)]


def check(ok, message):
    if not ok:
        raise RuntimeError(message)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def disk_info(name):
    return plistlib.loads(subprocess.check_output(
        ["/usr/sbin/diskutil", "info", "-plist", name], timeout=12))


def validate(name, records, mounts, apply):
    disk, p1, p2 = records
    check(re.fullmatch(r"disk[1-9][0-9]*", name), "specify a whole disk, e.g. diskN")
    check(disk["DeviceIdentifier"] == name and disk["WholeDisk"] is True
          and disk["Internal"] is False and disk["RemovableMedia"] is True
          and disk["VirtualOrPhysical"] == "Physical" and disk["BusProtocol"] == "USB"
          and disk["Content"] == "GUID_partition_scheme"
          and disk["TotalSize"] == SIZE * BLOCK and disk["DeviceBlockSize"] == BLOCK,
          "not the expected external removable USB disk")
    for i, (p, (guid, start, length)) in enumerate(zip((p1, p2), PARTS), 1):
        check(p["DeviceIdentifier"] == name + "s" + str(i)
              and p["ParentWholeDisk"] == name and p["DiskUUID"].upper() == guid
              and p["PartitionMapPartitionOffset"] == start * BLOCK
              and p["TotalSize"] == length * BLOCK and p["DeviceBlockSize"] == BLOCK,
              "wrong partition identity")
    if apply:
        check(not disk.get("ReadOnlyMedia") and disk.get("Writable", True) is True, "disk not writable")
        check(all(not p.get("Mounted") and not p.get("MountPoint") for p in records)
              and not re.search(r"^/dev/r?" + name + r"(?:s[0-9]+)*\s", mounts, re.M),
              "whole disk must be unmounted")


def probe(name, apply):
    records = [disk_info(name + suffix) for suffix in ("", "s1", "s2")]
    mounts = subprocess.check_output(["/sbin/mount"], timeout=10, text=True)
    check(mounts.strip(), "empty mount table")
    validate(name, records, mounts, apply)


def wait_partitions(name, stage):
    print(stage, name, "等待两个分区重新可见并验证整盘未挂载。")
    for attempt in range(1, 13):
        try:
            probe(name, True)
            selected = unique()
        except (subprocess.CalledProcessError, subprocess.TimeoutExpired,
                plistlib.InvalidFileException, KeyError, NoMatch) as error:
            print(stage, "分区查询暂不可用", attempt, "/ 12", str(error))
            if attempt == 12:
                raise RuntimeError(stage + " 分区未能重新确认，停止。") from error
            time.sleep(1)
            continue
        check(selected == name, "USB device changed")
        print(stage, "设备及分区核验通过。")
        return


class NoMatch(RuntimeError):
    pass


class Raw:
    def __init__(self, name, apply):
        check(sys.platform == "darwin" and re.fullmatch(r"disk[1-9][0-9]*", name),
              "macOS whole disk identifier required")
        self.name, self.apply = name, apply
        self.path = "/dev/r" + name
        self.node = os.lstat(self.path)
        check(stat.S_ISCHR(self.node.st_mode), "not a raw disk")
        wait_partitions(name, "独占打开前" if apply else "只读打开前")
        check(os.path.samestat(self.node, os.lstat(self.path)), "raw device replaced before open")
        flags = (os.O_RDWR | os.O_EXCL) if apply else os.O_RDONLY
        self.fd = os.open(self.path, flags | os.O_NOFOLLOW | os.O_CLOEXEC)

    def guard(self):
        # An exclusive whole-disk descriptor may hide partition nodes from diskutil.
        self.stable()
        # Darwin sys/disk.h DKIOCGETBLOCKSIZE and DKIOCGETBLOCKCOUNT
        check(struct.unpack("=I", fcntl.ioctl(self.fd, 0x40046418, bytes(4)))[0] == BLOCK
              and struct.unpack("=Q", fcntl.ioctl(self.fd, 0x40086419, bytes(8)))[0] == SIZE,
              "raw device geometry mismatch")

        if self.apply:
            check(struct.unpack("=I", fcntl.ioctl(self.fd, 0x4004641d, bytes(4)))[0] == 1,
                  "raw disk not writable")

    def stable(self):
        for node in (os.fstat(self.fd), os.lstat(self.path)):
            check(stat.S_ISCHR(node.st_mode) and node.st_rdev == self.node.st_rdev
                  and os.path.samestat(self.node, node), "raw device changed")
        mounts = subprocess.check_output(["/sbin/mount"], timeout=10, text=True)
        check(mounts.strip() and (not re.search(
            r"^/dev/r?" + self.name + r"(?:s[0-9]+)*\s", mounts, re.M)), "mount changed")

    def read(self, lba, count):
        buf = os.pread(self.fd, count * BLOCK, lba * BLOCK)
        check(len(buf) == count * BLOCK, "short read")
        return buf

    def write(self,lba,data):
        end=lba+len(data)//BLOCK
        check(self.apply and 0<len(data)<=STEP and len(data)%BLOCK==0 and
              (ESP<=lba<end<=ROOT or ROOT<=lba<end<=ROOT+SECTORS),"write bounds")
        check(os.path.samestat(self.node,os.fstat(self.fd)),"descriptor changed")
        check(os.pwrite(self.fd,data,lba*BLOCK)==len(data),"short write")

    def flush(self):
        check(self.apply, "read-only")
        try:
            os.fsync(self.fd)
        except OSError as e:
            # Some raw Darwin character devices implement only the disk ioctl.
            if e.errno not in (errno.EINVAL, errno.ENOTSUP):
                raise
        fcntl.ioctl(self.fd, 0x20006416)  # DKIOCSYNCHRONIZECACHE


def identity(io):
    io.guard()
    check(sha(io.read(0, 34)) == PRIMARY and sha(io.read(SIZE - 33, 33)) == BACKUP,
          "primary or backup GPT mismatch")


def unique():
    listing = plistlib.loads(subprocess.check_output(
        ["/usr/sbin/diskutil", "list", "-plist", "external", "physical"], timeout=12))
    matches = []
    for entry in listing["AllDisksAndPartitions"]:
        name = entry["DeviceIdentifier"]
        if (not re.fullmatch(r"disk[1-9][0-9]*", name) or entry["Size"] != SIZE * BLOCK
                or [p["DeviceIdentifier"] for p in entry.get("Partitions", [])] != [name+"s1", name+"s2"]):
            continue
        try:
            probe(name, False)
        except (KeyError, RuntimeError):
            continue
        matches.append(name)
    if not matches:
        raise NoMatch("未检测到匹配的外接 USB 盘和两个分区")
    check(len(matches) == 1, "必须恰好有一块符合容量、分区及 GUID 的外接可移除 USB 盘")
    return matches[0]


def disk_action(action, name):
    check(action == "eject", "invalid action")
    subprocess.run(["/usr/sbin/diskutil", action, name], check=True, timeout=60)


ROOT, SECTORS = PARTS[1][1:]
SPAN = (LENGTH + SECTORS) * BLOCK
STEP = 256 * BLOCK
ORIGINAL = "4a512dd1a9a85bd70a3f593e3692d1bfa17fdde43cc51fc6787c57433392cd58"
SOURCE = "59f0c7f70ecf571fab3256503a8533bc6ffff4185b7513a70edcfdcd4ab2e6fa"
TAIL = "772b6f43ade0ebb4e1bbc88ce90488df030e2cefc11840bed29319879f013340"


def capture(io):
    identity(io)
    data = b"".join(io.read(ESP+i,STEP//BLOCK) for i in range(0,SPAN//BLOCK,STEP//BLOCK))
    check(len(data)==SPAN,"partition capture incomplete")
    identity(io)
    return data


def full_plan():
    # Write the whole root then the whole ESP, including identical sectors.
    check(ESP+LENGTH==ROOT and STEP%BLOCK==0, "invalid partition geometry")
    for start,stop in ((LENGTH*BLOCK,SPAN),(0,LENGTH*BLOCK)):
        for offset in range(start,stop,STEP):
            yield offset,min(STEP,stop-offset)


def put(io,lba,data):
    io.write(lba,data)
    check(io.read(lba,len(data)//BLOCK)==data,"write verification failed at "+str(lba))


def update(io,src,dst,plan):
    check(plan==list(full_plan()), "full partition plan required")
    identity(io)
    check(len(src)==len(dst)==SPAN and capture(io)==src,"unexpected USB contents")
    io.flush()
    done=[]
    try:
        for n,(offset,size) in enumerate(plan):
            if n%256==0:
                identity(io)
                print("更新进度",n,"/",len(plan))
            lba=ESP+offset//BLOCK
            check(io.read(lba,size//BLOCK)==src[offset:offset+size],"source changed")
            done.append((offset,size))
            put(io,lba,dst[offset:offset+size])
        io.flush()
        print("已刷新设备，开始完整回读 ESP、根分区及双 GPT。")
        check(capture(io)==dst,"full verification failed")
    except BaseException as error:
        try:
            identity(io)
            for n,(offset,size) in enumerate(reversed(done)):
                if n%256==0:
                    identity(io)
                put(io,ESP+offset//BLOCK,src[offset:offset+size])
            io.flush()
            check(capture(io)==src,"rollback verification failed")
        except BaseException as failure:
            raise RuntimeError("回退未核实，禁止启动，请保留备份。"+str(failure)) from error
        raise RuntimeError("操作失败，已回退并完整校验。"+str(error)) from error


def regular(path, length):
    fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
    with os.fdopen(fd, "rb") as source:
        st = os.fstat(fd)
        check(stat.S_ISREG(st.st_mode) and st.st_size == length, "unexpected image size")
        data = source.read(length)
        check(len(data) == length, "short image")
        return data


def images(folder):
    source = regular(folder / "source.img", ESP * BLOCK + SPAN)
    tail = regular(folder / "tail.img", 1024 * 1024)
    check(sha(source) == SOURCE and sha(tail) == TAIL, "backup changed")
    check(sha(source[:34*BLOCK]) == PRIMARY and sha(tail[-33*BLOCK:]) == BACKUP,
          "backup GPT mismatch")
    original = source[ESP*BLOCK:]
    check(sha(original) == ORIGINAL, "unexpected original partition pair")
    check(regular(folder / "esp.img", LENGTH*BLOCK) == original[:LENGTH*BLOCK] and
          regular(folder / "root-original.img", SECTORS*BLOCK) == original[LENGTH*BLOCK:],
          "partition extraction mismatch")
    target = (regular(folder / "esp-new.img", LENGTH*BLOCK) +
              regular(folder / "root-new.img", SECTORS*BLOCK))
    check(target != original, "no update")
    return original, target


def deploy(folder, target_sha):
    check(os.geteuid() == 0 and sys.platform == "darwin", "macOS sudo required")
    uid, gid = int(os.environ["SUDO_UID"]), int(os.environ["SUDO_GID"])
    check(uid > 0 and gid > 0, "expected ordinary invoking user")
    os.chdir("/")
    os.environ.clear()
    os.environ.update(PATH="/usr/bin:/bin:/usr/sbin:/sbin", LANG="en_US.UTF-8")
    # Never open local image files as root. Load all bytes once before writing.
    os.setegid(gid)
    os.seteuid(uid)
    first, last = images(folder)
    check(sha(last) == target_sha, "candidate changed")
    os.seteuid(0)
    os.setegid(0)
    name = unique()
    print("目标", name, "USB 62,914,560,000 B，正在核对备份与盘上原始内容。")
    print("目标 ESP 和根分区 SHA256", target_sha)
    io = Raw(name, True)
    try:
        update(io, first, last, list(full_plan()))
        print("PASS 双 GPT、ESP、根分区完整回读通过。")
    finally:
        os.close(io.fd)
    wait_partitions(name, "独占句柄已关闭")
    disk_action("eject", name)
    print("PASS 已安全弹出，可以拔盘。")


def command(folder):
    import shlex
    check(os.geteuid() > 0, "prepare this command without sudo")
    src = Path(__file__).resolve()
    code = src.read_bytes()
    check(0 < len(code) <= 65536, "invalid script size")
    _, last = images(folder)
    # Pin the exact code in a literal approved Terminal command. Never use
    # sudo python path/to/mutable.py or a second open after verification.
    launcher = ("import hashlib,sys;data=sys.stdin.buffer.read(65537);"
                "hashlib.sha256(data).hexdigest()==sys.argv[1] or sys.exit(1);"
                "exec(compile(data,\"gaokun3-verified\",\"exec\"))")
    args = ["/usr/bin/sudo", "/usr/bin/python3", "-I", "-S", "-B", "-u", "-c",
            launcher, sha(code), str(folder), sha(last)]
    return shlex.join(args) + " < " + shlex.quote(str(src))


if __name__ == "__main__":
    try:
        if len(sys.argv) == 3 and sys.argv[1] == "--command":
            print(command(Path(sys.argv[2]).resolve(strict=True)))
        elif (len(sys.argv) == 4 and sys.argv[0] == "-c" and
              re.fullmatch("[0-9a-f]{64}", sys.argv[1]) and
              re.fullmatch("[0-9a-f]{64}", sys.argv[3])):
            deploy(Path(sys.argv[2]), sys.argv[3])
        else:
            raise RuntimeError("use --command with an offline bundle directory")
    except (Exception, KeyboardInterrupt) as error:
        print("停止。请保留备份，未核实前请勿启动或拔盘。", error, file=sys.stderr)
        sys.exit(1)
