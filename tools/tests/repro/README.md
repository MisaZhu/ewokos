# Standalone libc reproductions

Run each from the repository root. Neither script is collected by the normal
test suite. The scripts extract the working tree's libc functions and require
Python 3 and a C99 compiler (`CC`, default `cc`).

```sh
python3 tools/tests/repro/repro_ipc_wait_budget.py
python3 tools/tests/repro/repro_wait_no_children.py
```

Exit **77** means every known discrepancy reproduced (XFAIL) and all control
cases passed. An XPASS means a previously failing case now meets its expected
contract. XPASS, an unfamiliar result, compiler failure, a crash or a timeout
all produce a nonzero code other than 77. Review each XPASS before promoting
the case to a regular regression test.

## IPC retry budget

The request and reply loops are exercised separately with perpetual retries
and a virtual clock. Each starts with eight yields, then pauses of 500, 1000,
2000, 4000, 8000 and finally 10000 microseconds per retry. The last reachable
sum below 2^32 is 4294965500. For a budget of 4294965501 through UINT32_MAX,
the next pause takes the sum to 4294975500 and the 32-bit accumulator wraps.
The harness stops at the first extra pause after exhaustion. This checks
budget accounting, not actual scheduler time or whether the loop eventually
returns after further wraps. The threshold assumes this exact backoff and a
single retry phase.

## waitpid with WNOHANG

The host replay uses an empty process table. With no children, waiting for
any child returns zero and leaves status alone. For a missing positive PID
the current timed-reclaim compatibility path returns that PID and status
zero. Both differ from the checked -1/ECHILD result with unchanged status.
An empty table cannot distinguish an invalid PID from a child already
reclaimed by the kernel.

For a guest check, build `waitprobe.c` as an ordinary standalone EwokOS
program with its SDK. Run it in a process with no initial children. It
forks and reaps one child with exit status 73 before checking that same PID
again. A fork/reap fixture failure exits 2. PID reuse or delayed reclamation
can change the second observation. This probe is excluded from guest images.
