"""提交数据的回归测试，运行前先执行 check_control.py。"""
import unittest

from check_control import ROOT, read, numeric, group


class YieldControlTest(unittest.TestCase):
    def test_handoff_after_two_returns(self):
        rows = list(numeric(ROOT/"control_handoff/pairs.csv"))
        self.assertEqual(len(rows), 28)
        for r in rows:
            self.assertEqual((r["A"],r["A_state"],r["A_move"]),(-1,"returned",-1))
            for arm in "BCD":
                self.assertEqual((r[arm+"_state"],r[arm+"_move"]),("cleared",3))
                self.assertGreater(r[arm], r["trigger"])

    def test_hold_order_does_not_force_wait(self):
        steps = {(r["run"],r["step"],r["id"]):r for r in numeric(ROOT/"control_handoff/example.csv")}
        self.assertEqual(steps[1,52,4]["rank"],0)
        self.assertEqual(steps[2,52,3]["rank"],0)
        self.assertEqual(steps[2,53,4]["to"],"28/54")
        self.assertEqual(steps[3,53,4]["to"],"27/54")
        self.assertEqual(steps[2,54,3]["to"],steps[3,54,3]["to"])

    def test_only_authorized_arms_change_actions(self):
        root = ROOT/"control_results"
        runs = {r["run"]:r["method"] for r in numeric(root/"runs.csv")}
        rows = group(numeric(root/"actions.csv"),lambda r:runs[r["run"]])
        for arm in "ABCD":
            self.assertEqual(len(rows[arm]),512)
            for r in rows[arm]:
                self.assertEqual(r["completed"]+r["aborted"],r["planned"])
                if arm in "AD":
                    self.assertEqual((r["starts"],r["swaps"]),(0,0))
                if arm!="C":
                    self.assertEqual((r["planned"],r["changed"]),(0,0))
        self.assertGreater(sum(r["aborted"] for r in rows["C"]),0)

    def test_paired_accounting(self):
        rows = list(read(ROOT/"control_results/pairs.csv"))
        self.assertEqual(len(rows),512)
        self.assertEqual(sum(r["A"]=="-1" for r in rows),8)
        self.assertTrue(all(int(r[label])>0 for r in rows for label in "BCD"))
        comparison = list(numeric(ROOT/"control_results/comparison.csv"))
        for s in comparison:
            if s["group"]!="all":
                continue
            self.assertEqual(s["both"]+s["recovered"]+s["lost"],512)
            self.assertEqual(s["both"],s["faster"]+s["equal"]+s["slower"])


if __name__=="__main__":
    unittest.main()
