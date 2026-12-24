import json
from pathlib import Path
import tempfile
import unittest
from report_nsh_damage import audit, report

FLIP="P7_FLIP 143 1 2 5000 918000 0\n"
DRAW="P7_DRAW 143 1080 850 2 5000 0 2 0 0 477900\n"


class DamageTests(unittest.TestCase):
    def setUp(self):
        temp=tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root=Path(temp.name)
        self.path=self.root/"serial.log"

    def test_select_main_after_hit(self):
        self.path.write_text(FLIP+DRAW+"NSH_HIT {}\nNSH_RESULT ok\n"+
                             FLIP+DRAW+FLIP.replace("143","146")+DRAW.replace("143","146"))
        r=audit(self.path)
        self.assertEqual((r["draws"],r["flips"],r["copied_pixels"]),(1,1,5000))

    def test_fixture(self):
        self.path.write_text('P7_REGIONS {"step":0}\n'+FLIP+DRAW+
                             'P7_REGIONS {"step":1}\n'+FLIP+DRAW)
        self.path.with_name("regions.json").write_text(json.dumps([{"step":1}]))
        r=audit(self.path,True)
        self.assertEqual((r["hits"],r["flips"],r["results"]),(1,1,1))

    def test_mismatch_gate(self):
        for side in ["before","after"]:
            folder=self.root/side/"trace"
            folder.mkdir(parents=True)
            (folder/"11-Scene.log").write_text("NSH_HIT {}\nNSH_RESULT ok\n"+FLIP+DRAW)
        self.assertTrue(report(self.root)[0]["same_volume"])
        for bad in [FLIP.replace("918000 0","918000 1"),
                    DRAW.replace("0 0 477900","0 1 477900"),"P7_FLIP 143 2\n"]:
            (folder/"11-Scene.log").write_text(bad+"NSH_HIT {}\nNSH_RESULT ok\n"+FLIP+DRAW)
            with self.assertRaisesRegex(ValueError,"mismatch"):
                report(self.root)
