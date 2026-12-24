import unittest
from check_impact import read
from onset_features import feature, frame, OUT, BITS
from onset_stats import describe


class TestOnset(unittest.TestCase):
    def test_quick_window(self):
        for k in range(1,5):
            report = describe([("x",0,k+i) for i in range(3)],k,"all")
            self.assertEqual((report["next_step"],report["quick"]),(1,2))

    def test_persistent_cycle(self):
        rows = {1:(1,3,[-2100103,-2100103,0]),2:(1,3,[-2100102,-2100102,0])}
        def at_two():
            return feature([frame(rows,1,t) for t in (1,2)])
        state, mask = at_two()
        self.assertEqual(state,"chain")
        for bit in ("same","loop","linked_all"):
            self.assertTrue(mask & BITS[bit])
        rows[2][2][2] = -2100102
        self.assertEqual(at_two(), (state,mask))

    def test_blocker_changed(self):
        rows = {1:(1,3,[-2100103,-2100104,0]),2:(1,2,[-2100102,0]),3:(1,3,[0,-2100102,0])}
        _, mask = feature([frame(rows,1,t) for t in (1,2)])
        self.assertTrue(mask & BITS["switched"] and mask & BITS["linked_all"])
        self.assertFalse(mask & BITS["same"])
        rows[3][2][1] = 0
        self.assertEqual(feature([frame(rows,1,2)])[0],"clear")

    def test_independent_counts(self):
        counts = {(r["age"],r["group"]):r for r in read(OUT/"dynamics.csv")}
        for r in read(OUT/"prefix.csv"):
            if r["group"] in ("short","long"):
                continue
            c = counts[r["age"],r["group"]]
            self.assertEqual((r["eligible"],r["quick"],r["long"],r["at_least20"],r["very_long"]),
                             (c["n"],c["quick"],c["ge10"],c["ge20"],c["ge30"]))
            self.assertLessEqual(c["quick_no_found"],c["quick"])
        for age in (1,2,3):
            cur = counts[age,"all"]
            next_row = counts[age+1,"all"]
            self.assertEqual(cur["n"]-cur["quick"],next_row["n"]-next(
                r["next_step"] for r in read(OUT/"prefix.csv") if r["age"]==age+1 and r["group"]=="all"))

    def test_arms(self):
        for r in read(OUT/"actions.csv"):
            self.assertEqual(r["both"]+r["only_S"]+r["only_J"]+r["neither"],r["n"])
            for a in ("S_","J_"):
                self.assertLessEqual(r[a+"changed"],r["still"])
                self.assertLessEqual(r[a+"strict"],r[a+"finish_earlier"])


if __name__=="__main__":
    unittest.main()
