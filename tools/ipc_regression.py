"""Compare matched benchmark groups using medians of per-run P99s."""
import sys
from math import isfinite


def check_p99(reference, candidate, limit):
    """Each key identifies a workload. Values are (run count, median ns)."""
    if not isfinite(limit) or limit < 0:
        raise ValueError("P99 regression limit must be finite and non-negative")
    if not reference or reference.keys() != candidate.keys():
        raise ValueError("missing or mismatched benchmark configurations")
    passed = True
    for key, (runs, before) in reference.items():
        count, after = candidate[key]
        if count != runs or runs < 1:
            raise ValueError(f"mismatched run counts for {key}: {runs} vs {count}")
        if min(before, after) <= 0:
            raise ValueError(f"invalid P99 for {key}")
        change = 100 * (after - before) / before
        ok = change <= limit
        print(f"P99 {key} runs={runs} {before} -> {after} ns ({change:+.2f}%) "
              f"limit={limit:g}% {'PASS' if ok else 'FAIL'}", file=sys.stderr)
        passed &= ok
    return passed
