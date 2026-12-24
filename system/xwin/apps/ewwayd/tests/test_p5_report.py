"""Host tests for the serial trace report (python3 -B tests/test_p5_report.py)."""
import unittest

from p5_report import parse


class ReportTest(unittest.TestCase):
    def test_launch_and_cache(self):
        launches, _, _, stats = parse("""
P5_START id=1 app=a stage=request t_ms=12
P5_START id=1 app=a stage=mapped t_ms=31
P5_CACHE id=1 enabled=1 hits=2 misses=3 failed=0 read_us=7 transform_us=9 exec_us=10
P5_START id=1 app=a stage=frame t_ms=40
P5_START id=2 app=a stage=request t_ms=50
P5_START id=3 app=a stage=request t_ms=100
P5_START id=3 app=a stage=failed t_ms=103
P5_START id=4 app=a stage=request t_ms=15100
P5_START id=5 app=a stage=cancelled t_ms=15101
""", "test")
        self.assertEqual([r["status"] for r in launches],
                         ["mapped", "timeout", "failed", "missing", "cancelled"])
        app = stats["startup"]["a"]
        self.assertEqual(app["to_map_ms"]["p50"], 19)
        self.assertEqual(app["to_frame_ms"]["p99"], 28)
        self.assertEqual(app["cache_read_us"]["p95"], 7)
        self.assertEqual(app["cache_exec_us"]["n"], 1)
        self.assertEqual(stats["cache_hits"], 2)
        self.assertEqual(stats["diagnostics"], {})

    def test_multi_output_and_retry(self):
        def frame(seq, output, status):
            return (f"P5_FRAME seq={seq} out={output} result={status} t_ms=1 "
                    "rects=1 copy=8 alloc=0 area=2 output_px=1 compose_us=8 "
                    "wait_ms=0 flush_ms=2 loops=1 idle=0")

        log = "\n".join([frame(1, 0, 0), frame(1, 1, 1), frame(2, 1, -1),
                         frame(4, 1, 0), "P5_FRAME seq=5 out="])
        _, _, _, stats = parse(log, "test")
        frames = stats["frames"]
        self.assertEqual(frames["status"], {"ok": 2, "busy": 1, "failed": 1})
        self.assertEqual(frames["totals"]["copy"], 24)
        self.assertEqual(frames["output_total"], 2)
        self.assertEqual(frames["missing_sequences"], 1)
        self.assertEqual(stats["diagnostics"], {"invalid_FRAME": 1})


if __name__ == "__main__":
    unittest.main()
