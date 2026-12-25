import unittest
from recheck_stats import latency, comparison, summarize, verify, check_fresh, inspect_stalls
from recheck_audit import grouped, DEST


class RecheckTest(unittest.TestCase):
    def test_budget_boundary(self):
        t = latency([249900,250000,250100],"G","routing")
        self.assertEqual((t["avg"],t["over"],t["p99"]),(250.0,1,250.1))

    def test_timeout_pairing(self):
        sample = {("new15_1",i,"random"):{"E":{"finish":a},"G":{"finish":b}}
                  for i,(a,b) in enumerate([(110,100),(0,105),(130,0),(0,0)])}
        p = comparison(sample,"G","E","demo")
        self.assertEqual((p["n"],p["gain"],p["rescued"],p["lost"],p["both_timeout"]),(1,10,1,1,1))
        self.assertEqual(p["cap_gain"],8.75)

    def test_original_baseline_and_replay(self):
        old = grouped(DEST/"regression/runs.csv")
        self.assertEqual(len(old),18)
        for g in old.values():
            self.assertEqual(g["E"]["finish"],0)
            self.assertTrue(g["F"]["finish"] and g["G"]["finish"])

    def test_frozen_benchmark(self):
        data = verify(check_fresh())
        self.assertEqual(len(data),2048)
        self.assertEqual(list(inspect_stalls(data)),[])
        rows = list(summarize(data,"all"))
        self.assertEqual([r["done"] for r in rows],[2048]*4)
        self.assertTrue(rows[2]["replaced"] and rows[3]["started"])
