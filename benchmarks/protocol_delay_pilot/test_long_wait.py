"""核对等待段、单向依赖与互阻，重算统计表分母。"""
import unittest
from wait_cohort import OUT, read, segments, evidence


class Tests(unittest.TestCase):
    def test_stops(self):
        self.assertEqual(list(segments([-1]*9+[0]+[-1]*10+[2]+[-1]*30)), [(0,9),(10,10),(21,30)])
        self.assertEqual(list(segments([0,2,1])), [])

    def test_mutual(self):
        rows = {1:(1,2,[-2100103,0]), 2:(1,2,[-2100102,0])}
        self.assertTrue(evidence(rows,1,1)["mutual"])
        rows[2] = (1,2,[0,0])
        self.assertFalse(evidence(rows,1,1)["cycle"])

    def test_totals(self):
        for g in ("look","unseen26"):
            for x in read(OUT/f"{g}_counts.csv"):
                self.assertEqual(x["ticks"],sum(x[f] for f in ("current","history","simultaneous","no_descent","other")))
            for r in read(OUT/f"{g}_counter_summary.csv"):
                self.assertEqual(r["n"],r["faster"]+r["slower"]+r["equal"])
                self.assertEqual(r["n"],r["no_check"]+r["only_closed"]+r["no_path"]+r["found"])
        for r in read(OUT/"alarms.csv"):
            self.assertEqual(r["hit"],sum(r[f"lead{j}"] for j in range(1,5)))
            self.assertLessEqual(r["hit"],r["events"]-r["initial"])


if __name__=="__main__":
    unittest.main()
