import unittest

from yield_attribution import family, arrival, split, timeout, audit_tasks, spacing_paths


def job(pair, end):
    return dict(arr1=pair-2, arr2=pair, mixfinish=pair+3, dfinish=pair+6, finish=end)


class TestYieldTrace(unittest.TestCase):
    def test_only_prior_occupations_propagate(self):
        diffs = [dict(id=i,tick=t,against_new=reason) for i,t,reason in
                 [(22,24,""),(27,33,"22CPN"),(18,39,"27CP"),(2,39,"18C"),(9,40,"27N")]]
        paths = spacing_paths(diffs,{16,22})
        self.assertEqual(paths[18],[22,27,18])
        self.assertNotIn(2,paths)
        self.assertNotIn(9,paths)

    def test_four_routes(self):
        for n in (15,16):
            tasks = {j:dict(arr1=2*j-1,arr2=2*j,darr=2*n+j,oarr=3*n+j) for j in range(1,n+1)}
            for j in tasks:
                for d in (2*j-1,2*j,2*n+j,3*n+j):
                    self.assertEqual(family(d,n),j)
                    self.assertEqual(arrival(tasks,d),d)

    def test_critical_switch(self):
        base = {1:job(92,128),2:job(60,95)}
        alt = {1:job(46,82),2:job(61,96)}
        for a,b in ((base,alt),(alt,base)):
            d = split(a,b,{1})
            self.assertEqual((d["pair"],d["slack"],d["switch"],d["other"]),(46,14,1,0))

    def test_tie_preserves_membership(self):
        d = split({1:job(10,52),2:job(20,52)}, {1:job(8,47),2:job(11,49)}, {2})
        self.assertEqual((d["anchor"],d["ties"],d["other"],d["switch"]),(1,2,0,0))

    def test_missing_route_is_not_completion(self):
        t = {1:dict(issued=3,mixmod=2,finish=0)}
        audit_tasks(t,{"finish":0},1)
        with self.assertRaises(AssertionError):
            audit_tasks(t,{"finish":500},1)

    def test_slot_can_be_busy_after_last_move(self):
        runs = {"CANCEL":dict(occupied_by=32,finish=0),"REOPEN":dict(occupied_by=32,finish=115),
                "C":dict(finish=104)}
        actions = {"E":[dict(begin=32,end=32,id=21,method="S")],"CANCEL":[],
                   "REOPEN":[dict(begin=33,id=14,peer=13)]}
        out = timeout(688,33,runs,actions,{"CANCEL":[]})
        self.assertEqual((out["new_request"],out["cancel"],out["reopen"]),(14,0,115))
