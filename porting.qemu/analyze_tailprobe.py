"""Validate and pool same-core tailprobe logs from a single test configuration.

Build with make -C system/basic/bin/test ARCH=aarch64 HW=virt tailprobe.
Copy aarch64/tailprobe and aarch64/tailprobe-ns into /bin in a disposable
virt image. Run both from the serial session, then pass its logs here.
Each probe measures 1,000 queued and 1,000 AUTO requests after 12 warmups.
Only fully local, unmixed paths qualify. Including the warmups, queued must
show 0 direct/replies/returns and AUTO exactly 1012 of each. Both must show
zero remote calls. Retry a contaminated run separately, keeping the counters.
The traced build also times request, argument checks and reply in CNTVCT ticks.
Keep accelerators and kernels separate. Don't compare these pooled percentiles
directly to fastbench's median of per-run percentiles.
"""
import argparse
from collections import defaultdict
from pathlib import Path
import re


META = re.compile(r"tailprobe: mode=([01]) n=1000 warm=12 hz=(\d+) "
                  r"direct=(\d+) replies=(\d+) returns=(\d+) remote=(\d+)")
UINT_MAX = (1 << 32) - 1


def require(condition, message):
    if not condition:
        raise ValueError(message)


def runs(text):
    """Yield complete runs only. Infer tracing from row shape, not filenames."""
    rows, headers = defaultdict(list), []
    count = 0
    for line in text.splitlines():
        if line.startswith("tp "):
            _, side, mode, offset, *values = line.split()
            require(len(headers) == 2 and side in ("C", "S") and mode in ("0", "1"),
                    "unexpected row")
            group = rows[side, int(mode)]
            require(int(offset) == len(group) < 1000 and len(values) == 8, "lost or duplicate row")
            for value in values:
                fields = tuple(map(int, value.split(",")))
                require(all(0 <= n <= UINT_MAX for n in fields), "invalid unsigned field")
                group.append(fields)
        elif line == "tailprobe: PASS":
            require(len(headers) == 2, "missing mode")
            trace = bool(rows["S", 0])
            for mode in (0, 1):
                client, server = rows["C", mode], rows["S", mode]
                require(len(client) == 1000 and len(server) == (1000 if trace else 0), "incomplete run")
                require(all(len(c) == (3 if trace else 1) and c[-1] != UINT_MAX for c in client),
                        "invalid client clock or row")
                require(all(len(s) == 2 for s in server), "invalid server row")
            count += 1
            yield trace, headers[0], rows
            rows, headers = defaultdict(list), []
        elif line.startswith("tailprobe:"):
            header = META.fullmatch(line)
            require(header, "invalid header or guest failure: " + line)
            mode, hz, direct, replies, returns, remote = map(int, header.groups())
            require(mode == len(headers) and hz and (not headers or hz == headers[0]),
                    "inconsistent mode or clock")
            require(not remote and direct == replies == returns == mode * 1012,
                    "mixed path, excluded: " + line)
            headers.append(hz)
    require(count and not headers and not rows, "empty or truncated log")


def collect(logs):
    groups = defaultdict(list)
    for text in logs:
        for trace, hz, rows in runs(text):
            kind = "trace" if trace else "ns"
            for mode, name in enumerate(("queued", "auto")):
                key = kind, name, hz
                groups[key + ("outer",)].extend(c[-1] for c in rows["C", mode])
                if trace:
                    for (start, elapsed, _), (arrival, service) in zip(rows["C", mode], rows["S", mode]):
                        request = (arrival - start) & UINT_MAX
                        reply = elapsed - request - service
                        require(reply >= 0, "server interval outside client interval")
                        for stage, ticks in (("request", request), ("service", service), ("reply", reply)):
                            groups[key + (stage,)].append(ticks * 1_000_000_000 / hz)
    return groups


def report(values):
    samples = sorted(values)
    n = len(samples)
    quantiles = [samples[(p*n - 1)//1000] for p in (500, 950, 990, 999, 1000)]
    return n, *quantiles, sum(x > 5000 for x in samples)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("logs", nargs="+", type=Path)
    try:
        groups = collect(path.read_text() for path in parser.parse_args().logs)
    except (OSError, ValueError) as error:
        parser.error(str(error))
    print("variant mode hz stage n p50_ns p95_ns p99_ns p999_ns max_ns over_5us")
    for key, values in groups.items():
        print(*key, *report(values))
