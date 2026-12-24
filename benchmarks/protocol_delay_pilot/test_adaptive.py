import unittest
from adaptive_stats import paired, latency, verified, OUT
from check_impact import read


class TestAdaptive(unittest.TestCase):
    def test_inspection_reproduces_formal_runs(self):
        def index(r):
            return tuple(r[f] for f in ("layout","variant","level","arm"))
        formal={index(r):r for r in read(OUT/"runs.csv")}
        replay=list(read(OUT/"replay.csv"))
        self.assertEqual(len(replay),36)
        for r in replay:
            expected=formal[index(r)]
            self.assertTrue(all(expected[f]==v for f,v in r.items()))
        actions={}
        for r in read(OUT/"inspect.csv"):
            counts=actions.setdefault(index(r),[0,0])
            if r["chosen"]:
                self.assertTrue(r["planned_wait"] and not r["busy"])
                self.assertIn(r["eligible"],("S","J"))
                counts[r["age"]==4]+=1
        for r in replay:
            self.assertEqual(actions[index(r)],[r["S_tries"],r["J_tries"]])

    def test_timeout_pair(self):
        runs={}
        for i,(a,e) in enumerate(((120,110),(100,0))):
            runs[("new15_x",i,0)]={"A":{"finish":a},"E":{"finish":e}}
        pair=paired(runs,"E","A","example")
        self.assertEqual((pair["n"],pair["gain"],pair["cap_gain"]),(1,10,-195))

    def test_budget_boundary(self):
        record=latency([250000,250001],"A","routing")
        self.assertEqual((record["over"],record["over_pct"]),(1,50))

    def test_timeouts_traced(self):
        groups=verified()
        expected={(k,a) for k,v in groups.items() for a,r in v.items() if not r["finish"]}
        logged={}
        for row in read(OUT/"stalls.csv"):
            k=(row["layout"],row["variant"],row["level"]),row["arm"]
            self.assertEqual(row["tick"],logged.get(k,0)+1)
            logged[k]=row["tick"]
        self.assertEqual(logged,{k:500 for k in expected})


if __name__=="__main__":
    unittest.main()
