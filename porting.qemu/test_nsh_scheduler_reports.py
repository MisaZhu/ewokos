"""Offline checks of scheduler evidence parsing."""
import json
from pathlib import Path
import tempfile
import unittest

from report_nsh_scheduler import summarize
from test_nsh_scheduler import frames


class Audit(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.path = Path(temp.name)
        self.log = self.path/"multi.log"
        self.data = self.path/"multi.json"
        self.log.write_text("P6_FRAME 0 1 1 0 40 40\nP6_FRAME 1 0 1 0 40 50\n"
                            "P6_FRAME 1 1 1 1 44 98\nP6_FRAME 2 0 1 0 46 52\n")
        rows = frames(self.log.read_text())
        self.record = dict(
            summary=dict(clicks=2, callbacks=3, secondary=1, batches=3, empty=1, idle=0, preceding=0),
            clicks=[dict(seq=1, observed="off", frames=rows[1:3], preceding=[], idle=[]),
                    dict(seq=2, observed="on", frames=rows[3:], preceding=[], idle=[])])
        self.data.write_text(json.dumps(self.record))

    def test_secondary_empty(self):
        result = summarize(self.path, "multi")
        self.assertEqual((result["secondary"], result["empty"], result["extra_main"]), (1, 1, 0))

    def test_missing_frame(self):
        self.log.write_text(self.log.read_text()+"P6_FRAME 2 0 1 1 10 80\n")
        with self.assertRaisesRegex(ValueError, "Unaccounted"):
            summarize(self.path, "multi")

    def test_stale_result(self):
        self.record["clicks"][1]["observed"] = "off"
        self.data.write_text(json.dumps(self.record))
        with self.assertRaisesRegex(ValueError, "Unexpected transition"):
            summarize(self.path, "multi")

    def test_no_damage(self):
        self.record["clicks"][1]["frames"][0]["empty"] = 1
        self.data.write_text(json.dumps(self.record))
        with self.assertRaisesRegex(ValueError, "Missing main window damage"):
            summarize(self.path, "multi")


if __name__ == "__main__":
    unittest.main()
