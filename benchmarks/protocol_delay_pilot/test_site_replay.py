"""复核干预数量、计分分母和归档中的典型反例。"""
from unittest import TestCase, main
from check_site_replay import ROOT, read

DATA=ROOT/"site_results"


class SiteReplayTest(TestCase):
    @classmethod
    def setUpClass(cls):
        cls.summary={r["group"]:r for r in read(DATA/"summary.csv")}
        cls.first=[r for r in read(DATA/"decisions.csv") if r["wave"]=="first"]

    def test_coverage(self):
        self.assertEqual(self.summary["original"]["total"],60818)
        self.assertEqual(self.summary["held"]["layouts"],32)
        self.assertEqual(len(self.first),10736)
        self.assertTrue(all(r["alternatives"]==3 for r in self.first))

    def test_timeout_is_not_a_win(self):
        self.assertEqual(sum(r["timeout"] for r in self.first),6)
        for r in self.first:
            self.assertGreater(r["best"],0)
            self.assertEqual(r["base"]-r["best"],r["gain"])
            self.assertEqual(r["faster"]>0,r["gain"]>0)
            self.assertEqual(r["faster"]+r["slower"]+r["equal"]+r["timeout"],3)

    def test_weighting(self):
        # 每个输入内各个首轮操作等概率。各输入只允许一次替换。
        weighted=sum(r["gain"]/r["n"] for r in self.first)
        data=self.summary["all"]
        self.assertAlmostEqual(100*weighted/data["total"],float(data["avg_pct"]),places=4)
        self.assertEqual(data["max_steps"],sum(r["max_gain"] for r in read(DATA/"by_input.csv")))

    def test_branch_disagreement(self):
        rows=[r for r in self.first if r["layout"]=="new25_27" and r["level"]==2 and r["op"]==23]
        self.assertEqual([(r["original"],r["chosen"],r["gain"]) for r in rows],[(77,76,37),(77,60,52)])
        for r in read(DATA/"paired_draws.csv"):
            self.assertLessEqual(0,r["shared_gain"])
            self.assertLessEqual(r["shared_gain"],r["separate_gain"])
            self.assertEqual(r["no_common_best"],int(r["shared_gain"]!=r["separate_gain"]))


if __name__=="__main__":
    main()
