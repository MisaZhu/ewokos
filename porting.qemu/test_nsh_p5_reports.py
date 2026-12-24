"""Offline checks for NSH P5 timing and repeated-action pairing."""
import json
from pathlib import Path
import tempfile
import unittest

import report_nsh_p5 as p5
from test_nsh_p5_repeat import match


def layout(seq, ns):
    return f"NSH_LAYOUT {seq} {ns}" + " 0" * (len(p5.p4.FIELDS)-2) + "\n"


def render(seq, frame, ns):
    return f"NSH_RENDER {seq} {frame} 20 10 {ns} 100 200 {ns+350}\n"


class Reports(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.log = self.root/"page.log"
        self.first = (layout(0, 1000) + render(0, 1, 1000) + "NSH_HIT press\n"
                      + layout(2, 2000) + render(2, 2, 2000))
        self.result = layout(2, 3000) + "NSH_RESULT ok\n"

    def test_result_inside_render(self):
        self.log.write_text(self.first + self.result + render(2, 3, 3000)
                            + layout(3, 4000) + render(3, 4, 4000))
        data, warnings = p5.collect(self.log, "Tree")
        self.assertFalse(warnings)
        self.assertEqual([r["frame"] for r in data["startup"]], [1])
        self.assertEqual([r["frame"] for r in data["interaction"]], [2, 3])
        self.assertEqual([r["frame"] for r in data["result"]], [3])
        self.assertEqual(p5.stats(data["result"])["render_p95_us"], 3.35)
        self.assertFalse(p5.collect(self.log, "Sound")[0]["interaction"])
        xp, _ = p5.collect(self.log, "xprocs")
        self.assertEqual([r["frame"] for r in xp["interaction"]], [2, 3, 4])
        self.assertFalse(xp["result"])

    def test_missing_and_mismatched_trailing_record(self):
        for suffix in ("", "NSH_RENDER corrupt\n", render(4, 3, 3000), render(2, 3, 9999)):
            self.log.write_text(self.first + self.result + suffix)
            samples, warning = p5.collect(self.log, "Scroll")
            self.assertIn("missing", warning)
            result = p5.stats(samples["result"])
            self.assertEqual(result["layout_max_us"], 3)
            self.assertEqual(result["render_n"], 0)
            self.assertIsNone(result["render_p95_us"])

    def test_paired_paint_and_submit(self):
        import report_nsh_stages as stages
        frames = [dict(paint_ns=9000, submit_ns=1000), dict(paint_ns=1000, submit_ns=9000), {}]
        summary = p5.stats(frames)
        runs = stages.audit([[0, 0, 0, 0, 9, 1, 10], [0, 0, 0, 0, 1, 9, 10]])
        for rank in (50, 95):
            key = f"paint_submit_p{rank}_us"
            self.assertEqual(summary[key], 10)
            self.assertEqual(runs[key], 10)
            self.assertIsNone(p5.stats([{}])[key])

    def test_repeated_hits(self):
        target = {"id": 31}
        hit = dict(kind="press", control="TreeItem", id=31, events=1)
        state = dict(active=True, stats=dict(painted=3, pixels=44))
        text = ("NSH_HIT "+json.dumps(hit)+"\n"+layout(5, 680)+"P5_STATE "+
                json.dumps(state)+"\n"+render(5, 7, 680))
        record = match(text, "Tree", target, True)
        self.assertEqual(record["frame"], 7)
        self.assertIsNone(match(text, "Tree", target, False))
        with self.assertRaises(RuntimeError):
            match(text, "Tree", {"id": 50}, True)
        folder = self.root/"repeat"
        folder.mkdir()
        path = folder/"Tree.jsonl"
        with path.open("w") as stream:
            for step in range(1, 21):
                record.update(page="Tree", step=step, frame=step)
                state["active"] = bool(step % 2)
                record["state"] = state
                print(json.dumps(record), file=stream)
        self.assertEqual(len(p5.repeat(self.root, "Tree")), 20)
        path.write_text("")
        with self.assertRaises(ValueError):
            p5.repeat(self.root, "Tree")


if __name__ == "__main__":
    unittest.main()
