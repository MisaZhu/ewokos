"""Raw tailprobe protocol checks. No guest or kernel needed."""
import unittest

from analyze_tailprobe import collect, report


def log(trace):
    lines = []
    for mode, hits in enumerate((0, 1012)):
        lines.append(f"tailprobe: mode={mode} n=1000 warm=12 hz=1000000000 "
                     f"direct={hits} replies={hits} returns={hits} remote=0")
    # Client starts four ticks before wrap. Service starts five ticks later.
    for side in ("CS" if trace else "C"):
        row = ("4294967292,10,20" if side == "C" else "1,2") if trace else "20"
        for mode in (0, 1):
            for i in range(0, 1000, 8):
                lines.append(f"tp {side} {mode} {i}" + (" " + row) * 8)
    lines.append("tailprobe: PASS")
    return "\n".join(lines) + "\n"


class TestTailProbe(unittest.TestCase):
    def test_wrap_and_separate_variants(self):
        data = collect([log(True) + log(False), log(False)])
        self.assertEqual(len(data), 10)
        for mode in ("queued", "auto"):
            self.assertEqual(data["ns", mode, 10**9, "outer"], [20] * 2000)
            for stage, ns in [("request", 5), ("service", 2), ("reply", 3), ("outer", 20)]:
                self.assertEqual(data["trace", mode, 10**9, stage], [ns] * 1000)

    def test_nearest_rank(self):
        self.assertEqual(report(range(1, 1001)), (1000, 500, 950, 990, 999, 1000, 0))
        self.assertEqual(report([5000, 5001])[-1], 1)

    def test_reject_bad_runs(self):
        full = log(True)
        for old, new in [("tp S 1 8 ", "tp S 1 0 "), ("tp C 0 0 ", "tp C 0 8 "),
                         (",10,20", ",6,20"), (",10,20", ",10,4294967295"),
                         ("tailprobe: PASS", ""), ("tailprobe: PASS", "tailprobe: FAIL"),
                         ("hz=1000000000", "hz=0")]:
            with self.subTest(new=new), self.assertRaises(ValueError):
                collect([full + full.replace(old, new, 1)])
        for field in ("direct=1011", "replies=1011", "returns=1011", "remote=1"):
            old = "remote=0" if field == "remote=1" else field.replace("1011", "1012")
            with self.assertRaisesRegex(ValueError, field):
                collect([full.replace(old, field, 1)])


if __name__ == "__main__":
    unittest.main()
