"""Compile the real legacy IPC retry loop against a virtual scheduler.

See README.md for exit codes. Each phase has an independent
watchdog. Allow one indivisible pause to cross the budget, but never a second
pause after exhaustion. No host sleep or real IPC is performed.
"""
import os
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[3]
LIB = ROOT / "system/basic/libc/libewoksys/ewoksys"


def main():
    ipc = (LIB / "src/ipc.c").read_text()
    header = (LIB / "include/ewoksys/ipc.h").read_text()
    errors = (ROOT / "kernel/kernel/include/syscalls.h").read_text()
    defs = header[header.index("#define  IPC_POLL_YIELDS"):header.index("} ipc_poll_t;") + len("} ipc_poll_t;")]
    retry = re.search(r"^#define\s+IPC_ERROR_RETRY\s+\S+", errors, re.M)[0]
    functions = ipc[ipc.index("    uint32_t ipc_poll_pause("):ipc.index("    inline int ipc_call_wait(")]
    program = r"""
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <setjmp.h>
""" + defs + "\n" + retry + r"""
typedef int proto_t;
static void clear(proto_t *p) { *p = 0; }
static struct { void (*clear)(proto_t *); } methods = {clear};
#define PF (&methods)
#define SYS_YIELD 0
static uint64_t elapsed;
static uint32_t budget;
static unsigned pauses;
static bool reply_phase;
static jmp_buf watchdog;

static void pause_for(uint32_t amount) {
    if (++pauses > 1000000) longjmp(watchdog, 2);
    if (elapsed >= budget)
        longjmp(watchdog, elapsed == 4294975500ULL && amount == 10000 ? 1 : 2);
    elapsed += amount;
}
#define syscall0(code) pause_for(0)
#define usleep(step) pause_for(step)
static int ipc_call_try(int pid, int op, const proto_t *in, bool reply) {
    return reply_phase ? 1 : IPC_ERROR_RETRY;
}
static int ipc_reply_try(int pid, int ticket, proto_t *out) {
    return IPC_ERROR_RETRY;
}
""" + functions + r"""
static int run(bool reply, uint32_t limit) {
    elapsed = pauses = 0;
    reply_phase = reply;
    budget = limit;
    proto_t out;
    int expected = limit > 4294965500U; /* first overflowing pause */
    int outcome;
    switch (setjmp(watchdog)) {
    case 0: {
        int result = ipc_call_bounded(1, 0, NULL, &out, budget);
        outcome = result != IPC_ERROR_RETRY || elapsed < limit ||
                  elapsed - limit >= IPC_POLL_STEP_MAX_US ? 2 : 0;
        break;
    }
    case 1: outcome = 1; break;
    default: outcome = 2; break;
    }
    const char *label = outcome == 0 ? (expected ? "XPASS" : "PASS") :
                        outcome == 1 && expected ? "XFAIL" : "FAIL";
    printf("%s %s budget=%u virtual_us=%llu pauses=%u\n", label,
           reply ? "reply" : "request", limit, (unsigned long long)elapsed, pauses);
    return outcome != expected;
}
int main(void) {
    uint32_t budgets[] = {0, 1, IPC_POLL_STEP_MIN_US, 25000, 4294965500U, 4294965501U, UINT32_MAX};
    int failures = 0;
    for (int phase = 0; phase < 2; phase++)
        for (unsigned i = 0; i < sizeof(budgets)/sizeof(budgets[0]); i++)
            failures += run(phase, budgets[i]);
    return failures ? 1 : 77;
}
"""
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "wait_budget"
        subprocess.run([os.environ.get("CC", "cc"), "-std=c99", "-O2", "-Wall", "-Werror",
                        "-x", "c", "-", "-o", exe], input=program, text=True, check=True)
        return 77 if subprocess.run([exe], timeout=5).returncode == 77 else 1


if __name__ == "__main__":
    raise SystemExit(main())
