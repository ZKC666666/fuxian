"""四组配对、计时和相同前缀核验。只从已归档的数据选择诊断时刻。"""
import sys
from pathlib import Path
from math import ceil
from statistics import mean, median
from collections import defaultdict
from random import Random

from check_impact import read as numeric
from check_yield_survey import identity, starts, diagnose, streaks
from evaluate_priority import read, save, group

ROOT = Path(__file__).resolve().parents[2]
ARCHIVE = ROOT/"survey_results"
ARMS = "ABCD"


def prepare(folder):
    cases = {r["run"]:r for r in numeric(ARCHIVE/"timeouts.csv")}
    sequences = {s[0]["run"]:s for s in streaks(numeric(ARCHIVE/"attempts.csv"))
                 if s[-1]["end"] == 500}
    assert len(cases) == 28 and cases.keys() == sequences.keys()
    folder.mkdir(exist_ok=True)
    with (folder/"triggers.txt").open("w", encoding="utf-8") as out:
        for i, r in cases.items():
            first, second, third = sequences[i][:3]
            assert first["state"] == second["state"] == "returned"
            name = ",".join(map(str, (*identity(r),r["method"])))
            out.write(f"{name} {third['step']}\n")


def load(folder, main):
    previous = {(*identity(r), r["method"]):r for r in numeric(ARCHIVE/"diagnosis.csv")}
    source = {identity(r):r for r in read(ARCHIVE/"inputs.csv")}
    inputs = list(read(folder/"inputs.csv"))
    assert all(source[identity(r)] == r for r in inputs)
    if main:
        assert len(inputs) == len(set(map(identity, inputs))) == 512
    runs = list(numeric(folder/"runs.csv"))
    actions = list(numeric(folder/"actions.csv"))
    assert len(runs) == len(actions) == len(inputs)*4
    attempts = starts(folder, runs, None)
    diagnose(folder,runs,attempts)
    matched = defaultdict(dict)
    delayed = folder.name == "control_handoff"
    triggers = {}
    if delayed:
        triggers = dict(line.split() for line in (folder/"triggers.txt").read_text().splitlines())
    for index,(r,s) in enumerate(zip(runs,actions),1):
        assert r["run"] == s["run"] == index
        label = r["method"]
        case = (*identity(r),s["ranking"])
        assert label not in matched[case]
        matched[case][label] = r
        if label == "A" or (label == "D" and not delayed):
            old = previous[case if label=="A" else (*identity(r),"base")]
            for k in ("finish","edges","commands","waits","returned","repeats","starts","flips"):
                assert old[k]==r[k], (k, old, r)
        assert (label=="C" or not s["planned"]) and s["planned"] >= s["completed"]+s["aborted"]
        assert label in ("B","C") or not s["swaps"]
        r.update(swaps=s["swaps"], protected=s["starts"], planned=s["planned"],
                 changed=s["changed"], completed=s["completed"], aborted=s["aborted"])
    by_step = {(x["run"],x["step"],x["a"],x["b"]):x for x in attempts}
    rows = []
    for case,arms in matched.items():
        assert set(arms)==set(ARMS)
        if not main:
            assert arms["A"]["finish"]==-1
        else:
            assert case[-1]=="prior" and arms["D"]["finish"]>0
        row = dict(zip(("level","layout","variant","ranking"),case))
        row.update({label:r["finish"] for label,r in arms.items()})
        if delayed:
            t = int(triggers[",".join(map(str,case))])
            row["trigger"] = t
            selected = next(seq for seq in streaks([x for x in attempts if x["run"]==arms["A"]["run"]])
                            if seq[-1]["end"]==500)
            initial = selected[2]
            assert initial["step"]==t
            for label,r in arms.items():
                attempt = by_step[r["run"],t,initial["a"],initial["b"]]
                assert all(attempt[k]==initial[k] for k in ("wanted","from_a","from_b","to_b"))
                row[f"{label}_state"]=attempt["state"]
                row[f"{label}_move"]=attempt["next_move_a"]-t if attempt["next_move_a"] else -1
        rows.append(row)
    assert len(rows)==(512 if main else 28)
    save(folder/"pairs.csv",rows)
    return list(matched.values())


def paired(group_name,cases):
    rows = []
    for left,right in ("BA","CB","AD","BD","CD"):
        pairs = [(c[left]["finish"],c[right]["finish"]) for c in cases]
        done = [(a,b) for a,b in pairs if min(a,b)>0]
        delta = [b-a for a,b in done]
        ref = sum(b for a,b in done)
        rows.append(dict(group=group_name,test=left,ref=right,both=len(done),
                         recovered=sum(a>0>b for a,b in pairs),lost=sum(a<0<b for a,b in pairs),
                         faster=sum(d>0 for d in delta),equal=delta.count(0),
                         slower=sum(d<0 for d in delta),saved=sum(delta),ref_steps=ref,
                         saved_pct=round(100*sum(delta)/ref,4) if ref else ""))
    return rows


def timing(folder):
    result = defaultdict(list)
    for r in read(folder/"times.csv"):
        times = [int(t) for t in r["ns"].split()]
        assert times and min(times)>=0
        assert int(r["round"])==len(result[int(r["run"])])+1
        result[int(r["run"])].append(times)
    assert len(result)==2048 and all(len(x)==4 and len(set(map(len,x)))==1 for x in result.values())
    return result


def summary(name,cases,measurements):
    for label in ARMS:
        runs = [c[label] for c in cases]
        done = [r for r in runs if r["finish"]>0]
        row = dict(group=name,arm=label,n=len(runs),done=len(done),
                   done_steps=sum(r["finish"] for r in done),
                   interrupted=sum(r["returned"]>0 for r in runs),
                   repeated=sum(r["repeats"]>0 for r in runs))
        for k in ("starts","returned","protected","swaps","planned","changed","completed","aborted"):
            row[k] = sum(r[k] for r in runs)
        if measurements:
            values = sorted(t for r in runs for batch in measurements[r["run"]] for t in batch)
            over = sum(t>250000 for t in values)
            row.update(decisions=len(values),mean_us=round(mean(values)/1000,3),
                       median_us=median(values)/1000,p99_us=values[ceil(.99*len(values))-1]/1000,
                       over=over,over_pct=round(100*over/len(values),4))
        yield row


def intervals(cases):
    """追加分析。按规模分层，抽样单位为整套新布局，保留全部分支与配对方式。"""
    layouts = group(cases,lambda c:c["D"]["layout"])
    strata = group(layouts,lambda name:name.split("_")[0])
    assert len(strata)==4 and all(len(s)==16 for s in strata.values())
    assert all(len(rows)==6 for rows in layouts.values())
    totals = {name:tuple(sum(c[m]["finish"] for c in rows) for m in "BCD")
              for name,rows in layouts.items()}
    assert all(c[m]["finish"]>0 for c in cases for m in "BCD")
    rng=Random(8128)
    samples=defaultdict(list)
    for _ in range(10000):
        chosen=[totals[name] for s in strata.values() for name in rng.choices(s,k=16)]
        b,c,d=map(sum,zip(*chosen))
        for pair,value,ref in (("BD",b,d),("CD",c,d),("CB",c,b)):
            samples[pair].append(100*(ref-value)/ref)
    for pair,values in samples.items():
        values.sort()
        yield dict(test=pair[0],ref=pair[1],low_pct=round(values[249],4),high_pct=round(values[9749],4))


def analyze(folder,main):
    cases=load(folder,main)
    subsets={"all":cases}
    if main:
        subsets["old"]=[c for c in cases if c["D"]["level"]=="old"]
        subsets["new"]=[c for c in cases if c["D"]["level"]!="old"]
        save(folder/"layout_intervals.csv",list(intervals(subsets["new"])))
        subsets["all_completed"]=[c for c in cases if all(x["finish"]>0 for x in c.values())]
        for level in range(3):
            subsets[str(level)]=[c for c in cases if c["D"]["level"]==level]
    measurements=timing(folder) if main else {}
    save(folder/"summary.csv",[r for name,items in subsets.items() for r in summary(name,items,measurements)])
    save(folder/"comparison.csv",[r for name,items in subsets.items() for r in paired(name,items)])


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("请启用断言")
    if sys.argv[1:] == ["prepare"]:
        prepare(ROOT/"control_handoff")
    else:
        for name in sys.argv[1:]:
            analyze(ROOT/name,name not in ("control_focus","control_handoff"))
