"""复核旧测试全部输入与新测试中触发补选或延期的案例。回放不计入正式计时。"""
from collections import defaultdict
from statistics import mean
from adaptive_stats import key
from recheck_inputs import OUT, DEST
from check_impact import read, write


def grouped(path):
    g = defaultdict(dict)
    for row in read(path):
        arms = g[key(row)]
        assert row["arm"] not in arms
        arms[row["arm"]] = row
    return g


def main():
    old = grouped(OUT/"runs.csv")
    new = grouped(DEST/"runs.csv")
    regression = grouped(DEST/"regression/runs.csv")
    replay = grouped(DEST/"replay.csv")
    selected = {k for k,g in new.items() if g["F"]["reselected"] or g["G"]["chosen"]
                or not all(r["finish"] for r in g.values())}
    assert len(old) == 1024 and set(replay) == set(old)|selected
    assert set(regression) == {k for k,g in old.items() if not g["E"]["finish"]}
    for k,arms in replay.items():
        assert set(arms) == set("EFG")
        for a,row in arms.items():
            ref = new[k] if k in new else regression[k] if k in regression else old[k]
            if a in ref:
                assert all(ref[a][f] == v for f,v in row.items()), (k,a)
        if k in old:
            old[k].update(arms)
    for e in read(DEST/"rechecks.csv"):
        assert key(e) in replay and e["arm"] in ("F","G")
        assert e["started"] >= e["changed"] and (e["failed"] or e["delayed"])
        if e["delayed"]:
            assert e["arm"]=="G" and e["action"]=="J" and 5<=e["age"]<=7
        else:
            assert (e["age"],e["action"]) in ((2,"S"),(4,"J"))
    rows = []
    for name,cases in (("original",old),("failed_E",regression),
                       ("passed_E",{k:g for k,g in old.items() if g["E"]["finish"]})):
        for arm in "CEFG":
            times = [g[arm]["finish"] for g in cases.values()]
            done = [n for n in times if n]
            rows.append(dict(group=name,arm=arm,n=len(times),done=len(done),timeouts=len(times)-len(done),
                             avg_done=round(mean(done),4) if done else "",
                             capped=round(mean(n or 500 for n in times),4)))
    write(DEST/"regression_summary.csv",rows)
    print("verified",len(old),"old inputs and",len(selected),"new inputs in diagnostic replay")


if __name__ == "__main__":
    main()
