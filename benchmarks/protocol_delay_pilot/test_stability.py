"""分类边界、配对和规则选择的回归测试。运行时不要关闭 Python 断言。"""
import unittest
from stability_stats import classify, interval
from stability_screen import choose, metrics
from freeze_stability import manifest


class StabilityTests(unittest.TestCase):
    def test_categories(self):
        self.assertEqual(classify([1]*86 + [0]*26 + [-1]*16), "benefit")
        self.assertEqual(classify([-1]*86 + [0]*26 + [1]*16), "loss")
        self.assertEqual(classify([1]*86 + [0]*26 + [-10]*16), "unclear")
        self.assertEqual(classify([1]*85 + [0]*27 + [-1]*16), "unclear")
        self.assertEqual(classify([1]*86 + [0]*25 + [-1]*17), "unclear")
        self.assertEqual(classify([1]*26 + [0]*76 + [-1]*26), "sensitive")
        self.assertEqual(classify([1]*25 + [0]*77 + [-1]*26), "unclear")
        self.assertEqual(classify([0]*86 + [1]*21 + [-1]*21), "neutral")
        self.assertEqual(classify([None] + [1]*127), "timeout")

    def test_wire_identity(self):
        wires = manifest()
        self.assertEqual(len(wires), 64)
        self.assertEqual(sum(len(x[2]) for x in wires.values()), 666)
        self.assertEqual(sum(len(x[3]) for x in wires.values()), 8192)

    def test_selection_and_groups(self):
        flags = {(f"new15_{30000+i}", "reverse", j): {"x": int(j < 4), "y": 1}
                 for i in range(6) for j in range(8)}
        values = {k: [1 if x["x"] else -1]*64 for k, x in flags.items()}
        rule, _ = choose(flags, {k: classify(v) for k, v in values.items()})
        self.assertEqual(rule, ("x",))
        row = metrics("train", flags, values, rule)
        self.assertEqual((row["hits"], row["selected"], row["positive"]), (24, 24, 24))
        lo, hi = interval({"new15_30000": (1, 2), "new16_30001": (1, 6)}, lambda a, b: a/b)
        self.assertEqual((lo, hi), (.25, .25))


if __name__ == "__main__":
    unittest.main()
