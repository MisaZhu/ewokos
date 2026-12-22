"""Run with python3 tools/tests/test_ipc_legacy.py [baseline_git_revision].

Compile actual kernel admission and wakeup logic with host-only scheduler stubs.
No instruction-level concurrency or timing is simulated.
"""
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def build(revision=None):
    def source(name):
        path = "kernel/kernel/" + name
        if revision:
            return subprocess.check_output(["git", "show", revision + ":" + path],
                                           cwd=ROOT, text=True)
        return (ROOT / path).read_text()

    ipc = source("src/ipc.c")
    proc = source("src/proc.c")
    headers = source("include/kernel/ipc.h") + "\n" + source("include/procinfo.h")
    parts = []
    for macro in ("IPC_CTX_MAX", "IPC_MULTI_CORE", "IPC_NON_RETURN",
                  "IPC_CLIENT_PROC_INFLIGHT_MAX", "IPC_WAKE_BATCH_LIMIT"):
        parts.append(re.search(r"^#define\s+" + macro + r"\s+\S+", headers + "\n" + ipc, re.M)[0])
    if "client_process_id" in ipc:
        parts.append("#define PROCESS_LIMIT 1")
    parts.append('#include "ipc_legacy_host.h"')
    if "client_process_id" in ipc:
        header = source("include/kernel/proc.h")
        begin = header.index("static inline uint64_t proc_process_id(")
        parts.append(header[begin:header.index("\n}", begin) + 2])
    for name in ("ipc_waitq_unlink", "ipc_waitq_link_tail", "ipc_waitq_pop", "ipc_wait_item_clear_server",
                 "ipc_server_client_busy_locked", "ipc_server_client_proc_count_locked",
                 "proc_ipc_wakeup"):
        if name == "ipc_waitq_unlink" and "client_process_id" not in ipc:
            continue
        if name == "ipc_server_client_proc_count_locked" and name not in ipc:
            continue
        parts.append(re.search(r"^\w[\w *]+\b" + name + r"\([^;{}]*\) \{.*?^\}",
                               ipc, re.M | re.S)[0])
    # Isolate the decision before worker selection and the park before scheduling.
    assign = ipc.split("static proc_t* ipc_pool_assign(", 1)[1]
    parts += ["static bool deny(ipc_server_t* server, ipc_task_t* ipc) {",
              assign[assign.index("bool no_assign"):assign.index("if(!no_assign)")],
              "return no_assign; }"]
    park = proc[proc.index("void proc_ipc_pool_park("):]
    parts += [park[:park.index("if(worker == get_current_proc())")], "}"]
    with tempfile.TemporaryDirectory() as tmp:
        binary = Path(tmp) / "legacy"
        subprocess.run([os.getenv("CC", "cc"), "-std=c99", "-Wall", "-Werror",
                        "-I", str(Path(__file__).parent), "-x", "c", "-", "-o", binary],
                       input="\n".join(parts), text=True, check=True)
        return subprocess.check_output([binary], text=True).strip()


if __name__ == "__main__":
    if len(sys.argv) > 1:
        print("baseline", build(sys.argv[1]))
    print("working tree", build())
