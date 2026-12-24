"""Reproduce waitpid behavior with an empty process table. See README.md."""
import os
from pathlib import Path
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]


def main():
    impl = (ROOT / "system/basic/libc/libewoksys/src/sys/wait/wait.c").read_text()
    source = r"""
#include <stdio.h>
#include <errno.h>
#include <stdlib.h>
#define WAIT_HOST
#undef WNOHANG
#define waitpid test_waitpid
#define wait test_wait
typedef int pid_t;
typedef struct {int father_pid, type, pid, state;} procinfo_t;
enum {MAX_PROC_NUM = 32, WNOHANG = 1, TASK_TYPE_THREAD = 1, ZOMBIE = 7};
static int getpid(void) { return 12; }
static int proc_info(int pid, procinfo_t *p) { return -1; }
static int ewok_waitpid(int pid) { abort(); }
static void usleep(int t) { abort(); }
""" + impl[impl.index("static int wait_reap_child"):] + "\n" + (HERE / "waitprobe.c").read_text()
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "wait"
        subprocess.run([os.getenv("CC", "cc"), "-std=c99", "-Wall", "-Werror",
                        "-x", "c", "-", "-o", exe], input=source, text=True, check=True)
        return 77 if subprocess.run([exe], timeout=5).returncode == 77 else 1


if __name__ == "__main__":
    raise SystemExit(main())
