"""核查中断、重复及历史位置约束的边界条件。"""
import unittest

from check_yield_survey import classify, streaks
from frozen_pair import shortest


class SurveyTest(unittest.TestCase):
    def setUp(self):
        self.event = dict(run=1, step=1, a=3, b=4, from_a="29/52", from_b="27/52",
                          wanted="28/52", next_move_a=0)

    def follow(self, b, a="29/52"):
        return classify(self.event, [dict(step=2, a=a, b=b, rank_a=1, rank_b=0)])

    def test_order_is_not_return(self):
        self.assertEqual(self.follow("27/53")["state"], "censored")
        self.assertEqual(self.follow("27/54")["state"], "cleared")
        self.assertEqual(self.follow("27/52")["state"], "returned")
        self.event["next_move_a"] = 2
        self.assertEqual(self.follow("27/52", "29/51")["state"], "moved")

    def test_repeat_limits(self):
        rows = [dict(self.event, step=t, end=t+2, state="returned") for t in (1,11,21)]
        self.assertEqual(len(list(streaks(rows))), 1)
        for change in (dict(next_move_a=7), dict(end=2), dict(state="cleared"),
                       dict(wanted="29/53"), dict(run=2)):
            self.assertFalse(list(streaks([dict(rows[0], **change), *rows[1:]])))

    def test_previous_cell_blocks_first_move(self):
        a,b = (0,0),(3,0)
        target = (1,0),b
        areas = [{a, target[0]}, {b}]
        path = shortest(areas, (a,(2,0)), (a,b), target, None)
        self.assertEqual(path, [(a,b), (a,b), target])


if __name__ == "__main__":
    unittest.main()
