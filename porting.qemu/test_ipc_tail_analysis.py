"""Host-only regression checks for the IPC benchmark observer."""
import unittest
from unittest.mock import patch

import analyze_ipc_tail as analyzer
import test_ipc_router as runner


class HostWindows(unittest.TestCase):
    def setUp(self):
        self.state = {"run": 0, "offset": 0, "rows": []}
        self.log = ""

    def append(self, text, **snapshot):
        self.log += text
        with patch.object(runner, "host_snapshot", return_value=snapshot):
            runner.host_windows(self.log, 1, self.state)

    def test_fragmented_lines_and_unavailable_counters(self):
        self.append("fastbench: serving co")
        self.append("re=0\n", wall=100, cpu0_wait=50)
        self.append("fastbench: same queued n=100\n", wall=150, cpu0_wait=62, cpu1_wait=9)
        self.assertEqual(self.state["rows"], ["host: run=1 same queued wall=50 cpu0_wait=12"])

    def test_coincident_boundaries(self):
        self.append("fastbench: serving core=0\n", wall=200)
        self.append("fastbench: same queued n=100\nfastbench: same auto n=100\n", wall=210)
        self.assertEqual(self.state["rows"], [
            "host: run=1 same queued unresolved", "host: run=1 same auto unresolved"])

    def test_multiple_boots_reset_run_index(self):
        block = """Testing 16k with 1 cores
fastbench: start
fastbench: max_ns=40 over_1ms=0
fastbench: same queued n=100 p50_ns=1 p95_ns=2 p99_ns=3
fastbench: max_ns=50 over_1ms=0
fastbench: same auto n=100 p50_ns=4 p95_ns=5 p99_ns=6
fastbench: PASS
host: run=1 same queued unresolved
host: run=1 same auto wall=200 cpu0_wait=4
"""
        rows = list(analyzer.host_series(block * 2))
        self.assertEqual(len(rows), 4)
        self.assertEqual(rows[0][-1], {})
        self.assertEqual(rows[3][-1]["cpu0_wait"], "4")
        with self.assertRaises(ValueError):
            list(analyzer.host_series(block + "host: run=1 same auto unresolved\n"))


class ShardCounters(unittest.TestCase):
    audit = "ipcstat: objects=0 audit_errors=0\n"
    row = "ipcstat: core=0 shard_calls=717 shard_replies=723 fallback=2529\n"

    def test_stage_records_coexist_with_shards(self):
        header = "Testing 16k with 1 cores\n"
        ipi = "ipcstat: core=0 posted=3 kicks=2 merged=1\n"
        stage = "ipcstat: core=0 stage=match n=784 p99_us<=32 max_us=166\n"
        for extra in ("", self.row):
            self.assertEqual(list(analyzer.stages(header + ipi + extra + stage)),
                             [("16k", "1", "0", "match", "784", "<=32", "166")])
        with self.assertRaises(ValueError):
            list(analyzer.stages(header + self.row.replace("fallback", "missing")))

    def test_matrix_requires_hits_and_clean_audit(self):
        runner.check_counters(self.audit, 1, False)
        runner.check_counters(self.audit + self.row, 1, True)
        idle = "ipcstat: core=1 shard_calls=0 shard_replies=0 fallback=0\n"
        runner.check_counters(self.audit + self.row + idle, 2, True)
        for invalid in (self.audit, self.row, self.audit + self.row * 2,
                        self.audit + self.row.replace("717", "0"),
                        self.audit + self.row.replace("723", "0")):
            with self.assertRaises(RuntimeError):
                runner.check_counters(invalid, 1, True)
        for matrix in (True, False):
            with self.assertRaises(RuntimeError):
                runner.check_counters(self.audit + self.row + "audit_errors=1\n", 1, matrix)


if __name__ == "__main__":
    unittest.main()
