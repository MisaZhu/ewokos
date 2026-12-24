"""Offline kernel replacement on the known 64 MiB GK3 v030 FAT32 snapshot only."""
import argparse
from hashlib import sha256
import os
from pathlib import Path
import stat
import struct
import subprocess
import tempfile

ESP = '0f0088b092c378399c9da517bf89201589a833de61b31e8e5fca90d6aa4c18db'
OLD = '0b432a3ba6c1c73ef50b5ed569a768d1b086f76fe7146fe936b47b9c57750602'
KERNEL = b'/8GEN3      /KERNEL  BIN'
SECTOR = 512
FAT1 = 32 * SECTOR
FAT2 = FAT1 + 1009 * SECTOR
DATA = FAT2 + 1009 * SECTOR
END = 2 + (64 * 1024 * 1024 - DATA) // SECTOR



def check(ok, msg):
    if not ok:
        raise ValueError(msg)


def load(path, lo, hi):
    info = path.lstat()
    check(stat.S_ISREG(info.st_mode) and lo <= info.st_size <= hi, 'expected regular file: '+str(path))
    return path.read_bytes()


def cluster(c):
    check(2 <= c < END, 'invalid cluster')
    return DATA + (c-2)*SECTOR


def u32(image, offset):
    return struct.unpack_from('<I', image, offset)[0]


def walk(image):
    """Check all FAT chains, mirror, ownership, sizes and FSInfo. Keep raw directory offsets."""
    check(len(image) == 64*1024*1024 and image[FAT1:FAT2] == image[FAT2:DATA], 'size or FAT mismatch')
    used = set()
    files = {}

    def visit(name, index, pos, size=None):
        chain = []
        check(name not in files, 'duplicate file')
        while index < 0xffffff8:
            check(2 <= index < END and index not in used, 'bad, shared or cyclic chain')
            used.add(index)
            chain.append(index)
            index = u32(image, FAT1+4*index)
        if size is not None:
            check(len(chain) == (size+511)//512, 'wrong chain length')
            h = sha256()
            for c in chain:
                i = cluster(c)
                h.update(image[i:i+min(size, SECTOR)])
                size -= SECTOR
            files[name] = (h.hexdigest(), pos, chain)
            return
        for c in chain:
            for p in range(cluster(c), cluster(c)+SECTOR, 32):
                if image[p] == 0:
                    return
                if image[p] in (0xe5, 46) or image[p+11] & 8:
                    continue  # Deleted, . or .., volume labels and LFN slots.
                child = name + b'/' + bytes(image[p:p+11])
                first = struct.unpack_from('<H', image, p+20)[0]*65536 + struct.unpack_from('<H', image, p+26)[0]
                visit(child, first, p, None if image[p+11] & 16 else u32(image, p+28))

    visit(b'', u32(image, 44), 0)
    free = {i for i in range(2, END) if not u32(image, FAT1+4*i)}
    check(len(free)+len(used) == END-2, 'unowned clusters')
    for s in (1, 7):
        check(u32(image, SECTOR*s+488) == len(free), 'FSInfo free count')
    return files, free


def replace(original, payload):
    check(sha256(original).hexdigest() == ESP, 'unrecognized source ESP')
    files, _ = walk(original)
    digest, pos, old = files.pop(KERNEL)
    check(digest == OLD and old == list(range(old[0], old[0]+len(old))), 'unexpected original kernel')
    check(len(payload) == u32(original, pos+28), 'kernel size changed, in-place substitution unsafe')
    begin = cluster(old[0])
    end = begin + len(payload)
    return original[:begin] + payload + original[end:], files


def make(original, kernel, output):
    source = load(original, 64*1024*1024, 64*1024*1024)
    payload = load(kernel, 512*1024, 8*1024*1024)
    image, unchanged = replace(source, payload)
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        path = Path(tmp)/'esp.img'
        with path.open('xb') as out:
            os.fchmod(out.fileno(), 0o600)
            check(out.write(image) == len(image), 'short write')
            out.flush()
            os.fsync(out.fileno())
        subprocess.run(['/sbin/fsck_msdos', '-n', path], check=True)
        actual = path.read_bytes()
        check(actual == image, 'ESP readback failed')
        files, _ = walk(actual)
        digest, _, chain = files.pop(KERNEL)
        check(files == unchanged and digest == sha256(payload).hexdigest(), 'file readback failed')
        os.link(path, output)
        print('PASS unchanged files, offsets and chains:', len(files))
        print('Kernel', digest, len(payload), 'bytes;', len(chain), 'clusters starting at', chain[0])
        print(sha256(actual).hexdigest(), output)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    for name in ('original', 'kernel', 'output'):
        p.add_argument(name, type=Path)
    make(**vars(p.parse_args()))
