import math
import unittest
from simulate import BASE, RECOVERY, norm, simulate


class TestVigilance(unittest.TestCase):
    def test_idle(self):
        self.assertTrue(all(r["V"] == BASE for r in simulate({})))

    def test_residual_fear_does_not_retrigger(self):
        rows = simulate({0: {"fear": 1.}})
        for r in rows[2:]:
            self.assertGreater(r["fear"], 0)
            self.assertEqual(r["Q"], 0)
            self.assertAlmostEqual(r["V"], BASE+(rows[1]["V"]-BASE)*math.exp(-RECOVERY*(r["t"]-1)))

    def test_mixed(self):
        row = simulate({0: {"fear": .8, "anger": .8, "joy": .8}})[1]
        self.assertEqual(row["D-"], 0.)
        for sign in "+-":
            self.assertAlmostEqual(norm([row[k+sign] for k in "PAD"]), .8)

    def test_escalation(self):
        events = {t: {"fear": .5} for t in range(8)}
        rows = simulate({**events, 8: {"fear": .9}})
        self.assertLess(rows[8]["Q"], rows[1]["Q"])
        self.assertGreater(rows[9]["Q"], rows[1]["Q"])

    def test_sustained(self):
        for emotion in ("fear", "relief"):
            for h in (True, False):
                rows = simulate({t: {emotion: 1.} for t in range(500)}, 500, habituation=h)
                self.assertTrue(all(0 <= r["V"] <= 1 for r in rows))
                self.assertAlmostEqual(rows[-1]["V"], rows[-2]["V"])
