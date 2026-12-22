"""时间核算、局部网格穷举和真实轨迹交叉验证。"""
from pathlib import Path
from random import Random
from unittest import TestCase, main

from check_bottleneck import PARTS, completion, port_floor, read
from site_audit import cost, flexible
from wait_chains import record_waits, segments

DATA=Path(__file__).resolve().parents[2]/"bottleneck_results"


class DiagnosticTests(TestCase):
    def test_port(self):
        self.assertEqual(port_floor([12,3,3,4,20]),20)
        self.assertEqual(port_floor([3,2,2]),8)

    def test_parallel_switch(self):
        def branch(moves,idle):
            return dict(type="mix",duration=3,parents=[],lag=0,
                        routes=[dict(moved=moves,idle=idle)],finish=moves+idle+3)
        branches=[(1,branch(4,8)),(2,branch(11,0))]
        self.assertEqual(completion(branches,"actual"),15)
        self.assertEqual(completion(branches,"no_idle"),14)

    def test_episodes(self):
        self.assertEqual(list(segments([5,1,4,7,2])),[(1,2),(4,5),(7,7)])
        waits=("a","b","current")
        events={(t,a):dict(reason=2,common=b,active=b) for t in range(1,9) for a,b in [(1,2),(2,1)]}
        routes={d:dict(issued=1,arrived=8,current=8,a=0,b=0) for d in (1,2)}
        observed=list(record_waits(1,events,routes,waits))
        self.assertEqual([r["kind"] for r in observed],["current","current"])

    def test_free_region_scan(self):
        rng=Random(481)
        for _ in range(200):
            def point():
                return rng.randrange(12),rng.randrange(12)
            sources=[point() for _ in range(rng.randint(1,2))]
            busy,others=[point()],[point(),point()]
            bound=rng.randint(0,20)
            valid=[bound]
            for x in range(2,10):
                for y in range(2,10):
                    if any(max(abs(x-u),abs(y-v))<=3 for u,v in busy):
                        continue
                    if any(max(abs(x-u),abs(y-v))<=2 for u,v in others):
                        continue
                    valid.append(cost((x,y),sources))
            self.assertEqual(flexible(12,sources,busy,others,bound),min(valid))

    def test_replay(self):
        rows=list(read(DATA/"metrics.csv"))
        self.assertEqual(len(rows),512)
        self.assertEqual(sum(r["finish"] for r in rows),60818)
        for r in rows:
            self.assertEqual(sum(r[k] for k in PARTS),r["finish"])
            self.assertLessEqual(r["capacity_gain"],r["direct_gain"])
            self.assertLessEqual(r["chain8_gain"],r["current8_gain"])
        example=rows[487]
        self.assertEqual((example["chain8"],example["chain8_gain"]),(53,4))


if __name__=="__main__":
    main()
