"""Offline regression tests for P4 serial log reports. No QEMU required."""
import csv
import io
import json
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path

import report_nsh_layout as layout
import report_nsh_stages as stages


def frame(seq, ns):
    return f"NSH_LAYOUT {seq} {ns}" + " 0" * (len(layout.FIELDS)-2) + "\n"


def bench(app, n=51, result=0):
    samples = "".join(f"AUDIT batch [1,1,1,{i},2,3,{i+7}]\n" for i in range(n))
    return samples + f"""AUDIT batch broken
BENCH_LAT mode=batch stage=dispatch_return median_us=120 p95_us=200 max_us=300
BENCH_LAT mode=batch stage=consumed median_us=140 p95_us=400 max_us=500
BENCH_OK app={app} mode=batch n=50 launch_us=123 elapsed_us=830000 fps_x100=5991 window_cpu_x100=9599 heap_peak_bytes=82657280 async=1 first=0,1 pixels=abc,def
BENCH_DONE app={app} result={result}
"""


def read_csv(path):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        return list(csv.DictReader(stream))


class ReportTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.log = self.root/"sample.log"

    def test_interaction_boundaries(self):
        self.log.write_text(frame(1, 200) + "NSH_HIT press\n" + frame(2, 300)
                            + "NSH_LAYOUT corrupt\nNSH_HIT key\n" + frame(3, 500)
                            + "NSH_RESULT ok\n" + frame(4, 600))
        samples, warnings = layout.collect(self.log, "Switch", {})
        self.assertIn("malformed line", warnings)
        self.assertEqual([s["seq"] for s in samples["startup"]], [1])
        self.assertEqual([s["seq"] for s in samples["interaction"]], [2, 3])
        self.assertEqual([s["seq"] for s in samples["result"]], [3])
        sound, warning = layout.collect(self.log, "Sound", {})
        self.assertIn("no interaction layout sample", warning)
        self.assertIsNone(layout.stats(sound["interaction"])["p95_us"])

    def test_missing_result(self):
        self.log.write_text("NSH_HIT press\n" + frame(1, 900))
        samples, warnings = layout.collect(self.log, "Switch", {})
        self.assertIn("no NSH_RESULT", warnings)
        self.assertFalse(samples["interaction"])
        self.assertFalse(samples["result"])

    def test_pages_and_xprocs(self):
        for side in layout.SIDES:
            folder = self.root/side/"pages"
            folder.mkdir(parents=True)
            with (folder/"pages.jsonl").open("w") as stream:
                for index in range(75):
                    item = dict(name=f"Page{index}", image=f"{index}.png", loaded=True,
                                action={"target":"toggle"}, observed="on",
                                hits=[{"control":"Switch","events":1}],
                                error="bad" if side=="after" and index==0 else "")
                    print(json.dumps(item), file=stream)
                    (folder/f"{index}.log").write_text("NSH_HIT press\n" + frame(1, 1000)
                                                       + "NSH_RESULT ok\n")
            xp = self.root/side/"xp"
            xp.mkdir()
            (xp/"serial.log").write_text(frame(0, 9000)+frame(1, 1200)+frame(2, 1500))
            (xp.parent/"xp.log").write_text("01-search\nkey EditLine 10\nXPROCS_OK 2 samples\n")
        with redirect_stdout(io.StringIO()):
            layout.report(self.root)
        items = read_csv(self.root/"layout.csv")
        self.assertEqual(len(items), 76)
        page = items[0]
        self.assertEqual(page["before_passed"], "True")
        self.assertEqual(page["after_passed"], "False")
        self.assertEqual(json.loads(page["before_action"])["target"], "toggle")
        self.assertEqual(page["before_observed"], "on")
        self.assertEqual(json.loads(page["before_hits"])[0]["control"], "Switch")
        xp = items[-1]
        self.assertEqual(xp["before_hit_count"], "10")
        self.assertEqual(xp["before_interaction_n"], "2")
        self.assertEqual(xp["before_interaction_p95_us"], "1.5")

    def test_failed_or_short_run(self):
        for text in (bench("switch", 49), bench("switch", result=1), bench("xprocs")):
            self.log.write_text(text)
            with self.assertRaises(ValueError):
                stages.parse(self.log, "switch")

    def test_stage_pool(self):
        for side in stages.SIDES:
            for run in (1, 2, 3):
                folder = self.root/side/f"stage{run}"
                folder.mkdir(parents=True)
                for app in ("switch", "xprocs"):
                    (folder/f"{app}-batch-only.log").write_text(bench(app))
        with redirect_stdout(io.StringIO()):
            stages.report(self.root)
        frames = read_csv(self.root/"stage-frames.csv")
        self.assertEqual(len(frames), 600)
        self.assertEqual(frames[0]["layout_us"], "1")
        self.assertEqual(frames[-1]["layout_us"], "50")
        runs = read_csv(self.root/"stage-runs.csv")
        self.assertEqual(len(runs), 12)
        self.assertEqual(runs[0]["invalid_audits"], "1")
        self.assertEqual(runs[0]["warmup"], "1")
        metrics = {row["metric"]: row for row in read_csv(self.root/"stages.csv")}
        self.assertEqual(metrics["layout_p95_us"]["before"], "48")
        self.assertEqual(metrics["run_median_throughput_fps"]["after"], "59.91")
        self.assertEqual(metrics["run_median_consumed_p95_us"]["before"], "400")


if __name__ == "__main__":
    unittest.main()
