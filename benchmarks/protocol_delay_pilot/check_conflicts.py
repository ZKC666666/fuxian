"""核验原始输入、成对换序及独立计时轮次。项目根目录执行。"""
from collections import defaultdict
from itertools import product
from math import ceil
from pathlib import Path
from statistics import mean
import sys

from evaluate_priority import key, read, save

METHODS = ("original", "A", "D", "fixed")


def check_inputs(root):
    old = {key(r): r for p in Path("priority_results").glob("new*/inputs.csv") for r in read(p)}
    current = list(read(root/"inputs.csv"))
    assert len(current) == len(old) == 64
    assert {key(r): r for r in current} == old
    return {k:int(r["finish"]) for k,r in old.items()}


def check_runs(root, original):
    runs = defaultdict(dict)
    timings = defaultdict(list)
    rounds = set()
    for r in read(root/"runs.csv"):
        k, method, repeat = key(r), r["method"], int(r["round"])
        assert (k,method,repeat) not in rounds
        rounds.add((k,method,repeat))
        times = list(map(int,r["times_ns"].split()))
        finish, choices, swaps, count = (int(r[f]) for f in ("finish","choices","swaps","decisions"))
        assert 0 <= swaps <= choices <= count == len(times) and min(times)>=0
        assert finish == -1 or count <= finish <= 500
        if not swaps:
            assert finish == original[k]
        row = (finish,choices,swaps,count)
        assert runs[k].setdefault(method,row) == row
        if repeat:
            timings[k,method].extend(times)
    assert rounds == set(product(original,METHODS,range(5)))
    return runs,timings


def check_events(root, original):
    events = list(read(root/"events.csv"))
    audit = list(read(root/"audit_all.csv"))
    assert len(events)==len(audit)
    seen = set()
    paired = []
    for row,full in zip(events,audit):
        assert all(row[k]==full[k] for k in row if k!="reverse")
        assert int(row["base"])==original[key(row)]
        assert int(full["reverse"])==-1 or int(row["step"])<=int(full["reverse"])<=500
        x,y = (tuple(map(int,row[f].split("/"))) for f in ("preferred1","preferred2"))
        assert max(abs(x[0]-y[0]),abs(x[1]-y[1]))<2
        a,d = int(row["A"]),int(row["D"])
        assert a == (int(row["A1"])>int(row["A2"]))-(int(row["A1"])<int(row["A2"]))
        delta = float(row["D1"])-float(row["D2"])
        assert d == (delta>1e-10)-(delta< -1e-10)
        pair = key(row),tuple(sorted((row["first"],row["second"])))
        selected = a*d==-1 and pair not in seen
        assert bool(int(row["reverse"])) == selected
        if selected:
            assert row==full
            seen.add(pair)
            paired.append(dict(layout=row["layout"],variant=row["variant"],step=row["step"],
                               first=row["first"],second=row["second"],
                               A=int(row["base" if a>0 else "reverse"]),
                               D=int(row["base" if d>0 else "reverse"])))
    save(root/"paired.csv",paired)
    print("Events, inputs, unique ticks, strict disagreements, replayed, replay inputs:",
          len(events),len({key(r) for r in events}),len({(key(r),r["step"]) for r in events}),
          sum(int(r["A"])*int(r["D"])==-1 for r in events),len(paired),len({key(r) for r in paired}))
    return audit,paired


def compare(scope, left, right, pairs):
    complete = [(a,b) for a,b in pairs if min(a,b)>0]
    saved = [a-b for a,b in complete]
    return dict(scope=scope,reference=left,method=right,units=len(pairs),both=len(complete),
                recovered=sum(a<0<b for a,b in pairs),lost=sum(b<0<a for a,b in pairs),
                neither=sum(max(a,b)<0 for a,b in pairs),faster=sum(x>0 for x in saved),
                equal=saved.count(0),slower=sum(x<0 for x in saved),saved=sum(saved),
                reference_steps=sum(a for a,b in complete),method_steps=sum(b for a,b in complete))


def summarize(root,runs,timings,audit,paired):
    comparisons = [compare("single","A","D",[(r["A"],r["D"]) for r in paired]),
                   compare("audit","original","swap",[(int(r["base"]),int(r["reverse"])) for r in audit])]
    for a,b in (("original","A"),("original","D"),("original","fixed"),("A","D"),("fixed","D")):
        comparisons.append(compare("online",a,b,[(r[a][0],r[b][0]) for r in runs.values()]))
    save(root/"comparison.csv",comparisons)
    details = []
    for k,r in runs.items():
        details.append(dict(layout=k[0],variant=k[1],**{m:r[m][0] for m in METHODS},
                            **{m+"_swaps":r[m][2] for m in METHODS}))
    save(root/"outcomes.csv",details)
    common = [k for k,r in runs.items() if all(r[m][0]>0 for m in METHODS)]
    summary = []
    for scope,keys in (("all",list(runs)),("common",common)):
        for m in METHODS:
            t = sorted(v for k in keys for v in timings[k,m])
            finished = [runs[k][m][0] for k in keys if runs[k][m][0]>0]
            over = sum(x>250000 for x in t)
            summary.append(dict(scope=scope,method=m,inputs=len(keys),completed=len(finished),
                                total_steps=sum(finished),avg_steps=round(mean(finished),3),
                                changes=sum(runs[k][m][2] for k in keys),
                                changed_inputs=sum(runs[k][m][2]>0 for k in keys),
                                decisions=len(t),avg_us=round(mean(t)/1000,3),
                                p95_us=t[ceil(.95*len(t))-1]/1000,over=over,
                                over_pct=round(100*over/len(t),4)))
    save(root/"summary.csv",summary)


def check_prefix(root,runs,original):
    traces = list(read(root/"prefix.csv"))
    assert len(traces)==8
    assert {(r["variant"],int(r["limit"])) for r in traces}==set(product(("draw0","draw1"),range(4)))
    for r in traces:
        n = int(r["limit"])
        assert r["layout"]=="new15_2"
        assert sum(bool(r["swap"+str(i)]) for i in (1,2,3))==n
        if n==0:
            assert int(r["finish"])==original[key(r)]
        if n==3:
            assert runs[key(r)]["D"][2]==3 and int(r["finish"])==runs[key(r)]["D"][0]
    moves = {(r["variant"],int(r["limit"]),int(r["step"]),int(r["drop"])):r
             for r in read(root/"prefix_moves.csv")}
    for v,d in product(("draw0","draw1"),(22,27)):
        for step in (9,10):
            assert moves[v,2,step,d]["to"]==moves[v,3,step,d]["to"]
        assert moves[v,2,11,d]["to"]!=moves[v,3,11,d]["to"]
        assert moves[v,3,500,d]["to"]==moves[v,3,11,d]["to"]


def main(root):
    original = check_inputs(root)
    runs,timings = check_runs(root,original)
    audit,paired = check_events(root,original)
    check_prefix(root,runs,original)
    summarize(root,runs,timings,audit,paired)


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("需要启用核验断言")
    main(Path(sys.argv[1]))
