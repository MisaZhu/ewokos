"""Offline source compatibility gate. Never execute a guest syscall or binary."""
import argparse
import hashlib
from pathlib import Path

# Exact audited ABI sources in the board build (bddb82be2), the pre-Wayland
# virt checkout (a2f2d132e) and P3 (e89068c72). Unknown sources fail closed.
COMMON = {
    "include/syscalls.h": "424f78d9c45758e9785b953739f091d23d01fdacf52b277e123a1c5c734052ca",
    "include/ipc_msg.h": "f23d4eec54b86117998926f92eaf1ae940f291ac1261e98359a93d492c670bef",
    "src/svc.c": "01961f8a3e049372288b2b1d9adc47dcd161530badd5c10025acd4183ac7fc36",
    "src/mm/shm.c": "604ec49298b2dc308d8a514c664391b3d3dc748de796ec10008153c884f018ba",
}
MAILBOX = {
    "f8a86fa868dd68b874b9b086305cdb4d7ee5b2b817d83a665da4c7d31dd485c3",
    "4bc27509b9579b8b44a7fa959efd92edddaac80067acad5e69fc00441c1ad195",
}
TRANSPORT = {
    ("5d79677050b18e0e346d723d7b451e034e22ce7718a022bbb8ed55b94850ff81",
     "086c4484bf38cb28458bbbe5f9569b8d5b15b0b1d45ba590249d706b32ab6782"):
        "LEGACY_ONLY AF_UNIX + SysV shared memory, no memfd or SCM_RIGHTS",
    ("d2f1b70bd3965a9e913ada437d8d444e6b990638461b10ac7cf0652799f0bd40",
     "73fee56d8910b7714f1d45b071998b9c3cfddb47033850b51203a8b3c5d049cc"):
        "P3_SOURCE memfd and SCM_RIGHTS",
}


def classify(root):
    def digest(name):
        path = root / "kernel/kernel" / name
        if not path.is_file():
            return None
        return hashlib.sha256(path.read_bytes()).hexdigest()

    if any(digest(path) != value for path, value in COMMON.items()):
        return None
    if digest("src/mailbox.c") not in MAILBOX:
        return None
    return TRANSPORT.get((digest("include/posix_ipc.h"), digest("src/posix_ipc.c")))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("checkout", type=Path)
    result = classify(parser.parse_args().checkout)
    if not result:
        parser.error("UNKNOWN kernel source. No runtime probe attempted.")
    print(result)
    print("Source match only. This does not identify the running kernel.")
