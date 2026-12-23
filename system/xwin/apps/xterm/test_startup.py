"""Replay xterm launch callbacks with deterministic VFS and window failures."""
import os
from pathlib import Path
import subprocess
import tempfile


def test_startup():
    impl = Path(__file__).with_name("xterm.cc").read_text()

    def section(begin, end):
        start = impl.index(begin)
        return impl[start:impl.index(end, start)]

    source = r"""
#include <cassert>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
using ewokos_addr_t = uintptr_t;
struct fsinfo_t { ewokos_addr_t node; int mount_pid; };
struct vdevice_t {
    fsinfo_t mnt_info;
    bool terminated;
    void *extra_data;
    int (*mount)(vdevice_t*, fsinfo_t*, void*);
};
enum { FS_TYPE_CHAR = 5, O_RDWR = 2, VFS_BACKUP_FD0 = 125, VFS_BACKUP_FD1 = 126 };
static fsinfo_t target, opened;
static int reserved, removed, mounts, mount_result, creates, joined, thread_error;
static int fd, opens, closes, dups, bad_to = -1, env_error, env_calls;
static unsigned uuid = 42;
#define slog(...) ((void)0)
static int child = 7, execs, _shell_pid;
static uint64_t elapsed;
static uint64_t kernel_tic_ms(int) { return elapsed; }
static void usleep(int us) { elapsed += us / 1000; }
static int getpid() { return 8; }
static int getppid() { return 9; }
static int fork() { return child; }
static int run(const char*) { return -1; }
static int proc_exec(const char*) { ++execs; return 0; }
static int vfs_create(const char*, fsinfo_t* info, int, int, bool local, bool parents) {
    assert(local && !parents);
    info->node = reserved;
    return reserved ? 0 : -1;
}
static int vfs_get_by_name(const char*, fsinfo_t *info) { *info = target; return 0; }
static int vfs_del_node(ewokos_addr_t id) { assert(id == 11); ++removed; return 0; }
static int device_run(vdevice_t* dev, const char*, int, int, bool) {
    ++mounts;
    dev->mnt_info = target;
    fsinfo_t temp = {12, -1};
    if (dev->mount(dev, &temp, dev->extra_data)) return -1;
    return mount_result;
}
static void device_stop(vdevice_t* d) { d->terminated = true; }
#define pthread_create(t,a,f,p) (++creates, thread_error)
#define pthread_join(t,p) (++joined)
static int open(const char*, int) { ++opens; return fd; }
static int close(int n) { assert(n == fd); ++closes; return 0; }
static int dup2(int n, int to) { assert(n == fd && n != to); ++dups; return to == bad_to ? -1 : to; }
static int setenv(const char*, const char*, int) { ++env_calls; return env_error; }
static int vfs_get_by_fd(int, fsinfo_t *info) { *info = opened; return 0; }
static unsigned proc_get_uuid(int) { return uuid; }
""" + section("enum { WIN_FAILED", "static pthread_t") + section(
        "static int window_state()", "static void terminate_shell_session"
    ) + section("static int console_loop(", "static int console_dcntl(") + section(
        "static int console_mount(", "/* Before device_run"
    ) + impl[impl.index("static int set_stdio("):].replace("int main(", "int launch(") + r"""
int main() {
    const char* path = "/dev/test";
    vdevice_t dev = {};
    target = {99, 2};
    assert(serve_console(&dev, path) < 0 && !removed && !mounts); // collision
    reserved = 11;
    assert(serve_console(&dev, path) < 0 && !removed); // replaced before mount
    target = {11, 2};
    mount_result = -1;
    assert(serve_console(&dev, path) < 0 && removed == 1); // full mount table
    mount_result = 0;
    assert(!serve_console(&dev, path) && removed == 1); // VFS owns rollback

    assert(console_open(&dev, 0, 0, nullptr, 0, nullptr) < 0);
    thread_error = -1;
    assert(console_mounted(&dev, 0, nullptr) < 0 && creates == 1);
    thread_error = 0;
    assert(!console_mounted(&dev, 0, nullptr));
    _win_state = WIN_READY;
    assert(!console_open(&dev, 0, 0, nullptr, 0, nullptr));
    for (int state : {WIN_CLOSED, WIN_FAILED}) {
        _win_state = state;
        dev.terminated = false;
        assert(console_open(&dev, 0, 0, nullptr, 0, nullptr) < 0);
        console_loop(&dev, nullptr);
        assert(dev.terminated);
    }
    assert(joined == 2);

    auto attach = [&]() { return set_stdio(path, 7, 42); };
    assert(attach() > 0 && !opens);
    target = {12, 7};
    fd = -1;
    assert(attach() > 0 && !dups);
    fd = 3;
    opened = {13, 7};
    assert(attach() < 0 && closes == 1 && !dups);
    opened = target;
    uuid = 43;
    assert(attach() < 0 && closes == 2 && !dups);
    uuid = 42;
    for (int n : {0, 1, 125, 126, 3}) {
        fd = n;
        closes = dups = 0;
        assert(!attach());
        assert(closes == (n == 3) && dups == 3 + closes);
    }
    bad_to = 1;
    assert(attach() < 0 && closes == 2 && env_calls == 5);
    bad_to = -1;
    env_error = -1;
    assert(attach() < 0 && closes == 3 && env_calls == 6);
    child = -1;
    assert(launch(0, nullptr) == 1 && !execs);
    child = 7;
    env_error = 0;
    fd = -1;
    elapsed = 0;
    assert(launch(0, nullptr) == 1 && elapsed == 10000 && !execs);
    fd = 3;
    assert(launch(0, nullptr) == 1 && execs == 1); // even a zero exec return failed
    puts("PASS xterm reservation, mount failure, window lifecycle and stdio");
}
"""
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "startup"
        subprocess.run([os.environ.get("CXX", "c++"), "-std=c++14", "-Wall",
                        "-Werror", "-x", "c++", "-", "-o", exe],
                       input=source, text=True, check=True)
        subprocess.run([exe], check=True, timeout=5)


if __name__ == "__main__":
    test_startup()
