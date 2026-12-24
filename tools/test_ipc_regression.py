"""Check both IPC threshold CLIs without a guest or board."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
RPC = [ROOT / "porting.qemu/analyze_ipc_tail.py"]
BOARD = [ROOT / "tools/ipc_baseline.py", "--target", "raspi5"]
FAST = """Testing 16k with 1 cores
fastbench: start
fastbench: max_ns=200 over_1ms=0
fastbench: same queued n=100 p50_ns=1 p95_ns=2 p99_ns=100
fastbench: max_ns=200 over_1ms=0
fastbench: same auto n=100 p50_ns=1 p95_ns=2 p99_ns=100
fastbench: PASS
"""
SERIAL = ("ipcperf: machine=raspberry-pi5 arch=aarch64 cores=4 page=16384 timer_hz=1000 fine=1\n"
          + "".join(f"ipcperf: bytes={n} n=100 p50_ns=1 p95_ns=2 p99_ns=100\n"
                    for n in (64, 1024, 4096, 8192)))


class Thresholds(unittest.TestCase):
    def compare(self, script, old, new, code, limit="10"):
        with tempfile.TemporaryDirectory() as folder:
            before, after = Path(folder) / "old", Path(folder) / "new"
            before.write_text(old)
            after.write_text(new)
            result = subprocess.run([sys.executable, "-B", *script, after, "--baseline", before,
                                     "--max-p99-regression-pct", limit], text=True, capture_output=True)
            self.assertEqual(result.returncode, code, result.stderr)
            if script == BOARD and code != 2:
                self.assertEqual(json.loads(result.stdout)[0]["runs"], 5)

    def test_limit_inclusive_and_individual_regression(self):
        for script, record, count in ((RPC, FAST, 3), (BOARD, SERIAL, 5)):
            self.compare(script, record * count, record.replace("ns=100", "ns=110") * count, 0)
            worse = record.replace("ns=100", "ns=111", 1)
            self.compare(script, record * count, worse * count, 1)
            self.compare(script, record * count, worse + record * (count - 1), 0)
            self.compare(script, record * count, record * (count + 1), 2)
            self.compare(script, "", record * count, 2)
            self.compare(script, record * count, record * count, 2, "nan")

    def test_incomplete_or_different_workload(self):
        for bad in (FAST[:-10], FAST.replace("16k", "4k"), FAST.replace("n=100", "n=10"),
                    FAST.replace("1 cores", "4 cores"), FAST + "FAIL"):
            self.compare(RPC, FAST, bad, 2)
        for bad in (SERIAL * 4, SERIAL * 5 + SERIAL[:-15], SERIAL.replace("fine=1", "fine=0") * 5,
                    SERIAL.replace("16384", "4096") * 5, SERIAL.replace("pi5", "cm5") * 5):
            self.compare(BOARD, SERIAL * 5, bad, 2)


if __name__ == "__main__":
    unittest.main()
