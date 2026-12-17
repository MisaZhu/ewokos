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


if __name__ == "__main__":
    unittest.main()
