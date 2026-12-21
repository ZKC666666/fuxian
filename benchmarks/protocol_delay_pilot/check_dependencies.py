"""按等待液滴逐步重建候选阻挡关系。只读轨迹，不向路由器提供决策。"""
import csv
import gzip
import sys
from collections import Counter, defaultdict
from itertools import groupby
from pathlib import Path
from typing import NamedTuple

from evaluate_priority import read, save, key

DIRECTIONS = ((1, 0), (0, 1), (-1, 0), (0, -1))
NAMES = ("right", "down", "left", "up")
REASONS = ("current", "history", "planned", "clear", "no_descent")


class Drop(NamedTuple):
    pos: tuple
    old: tuple
    end: tuple
    goal: tuple
    wait: bool
    costs: tuple


def blockers(point, frame, ident, field):
    x, y = point
    return {j for j, drop in frame.items() if j != ident
            and abs(drop[field][0]-x) < 2 and abs(drop[field][1]-y) < 2}


def choices(frame, ident):
    drop = frame[ident]
    result = {}
    for name, (dx,dy), cost in zip(NAMES, DIRECTIONS, drop.costs[1:]):
        if cost < 0:
            continue
        q = (drop.pos[0]+dx, drop.pos[1]+dy)
        result[name] = (cost, *(blockers(q, frame, ident, k) for k in range(3)))
    return result


def classify(options):
    if not options:
        return "no_descent", set()
    free_now = [c for c in options if not c[1]]
    if not free_now:
        return "current", set.intersection(*(c[1] for c in options))
    free_past = [c for c in free_now if not c[2]]
    if not free_past:
        return "history", set()
    if all(c[3] for c in free_past):
        return "planned", set()
    return "clear", set()


def cycle_members(edges):
    # A cycle exists for a vertex only if a non-empty path returns to it.
    members = set()
    for start in edges:
        seen, stack = set(), list(edges[start])
        while stack:
            vertex = stack.pop()
            if vertex == start:
                members.add(start)
                break
            if vertex not in seen:
                seen.add(vertex)
                stack.extend(edges.get(vertex, ()))
    return members


def closed_group(alternatives):
    """Retain waiters with at least one in-group blocker per downhill direction."""
    group = set(alternatives)
    while group:
        remaining = {i for i in group if alternatives[i] and
                     all(option & group for option in alternatives[i])}
        if remaining == group:
            break
        group = remaining
    return group


def tests():
    clear = set()
    assert classify([(1,{2},{2},{2}), (1,{3},clear,clear)]) == ("current",clear)
    assert classify([(1,{2,3},clear,clear), (1,{2},clear,clear)]) == ("current",{2})
    assert classify([(1,clear,{2},clear)]) == ("history",clear)
    assert classify([(1,clear,clear,{2})]) == ("planned",clear)
    assert classify([(1,{2},clear,clear), (1,clear,clear,clear)]) == ("clear",clear)
    assert cycle_members({1:{2},2:{3},3:{2}}) == {2,3}
    assert cycle_members({1:{2},2:{3},3:{1}}) == {1,2,3}
    assert closed_group({1:[{2},{3}],2:[{1,3}],3:[{1},{2}]}) == {1,2,3}
    assert closed_group({1:[{2},{3}],2:[{1}],3:[set()]}) == set()
    def idle(p):
        return Drop(p,p,p,(-1,-1),False,())
    frame = {1:idle((2,2)),2:idle((4,1)),3:idle((4,3))}
    assert blockers((3,2),frame,1,0) == {2,3}
    frame[2] = Drop((5,1),(4,1),(5,1),(-1,-1),False,())
    del frame[3]
    assert not blockers((3,2),frame,1,0) and blockers((3,2),frame,1,1)=={2}


def parse(rows):
    frame = {}
    for row in rows:
        v = tuple(map(int,row[2:12]))
        ident = v[0]
        assert ident not in frame and len(row)==17
        frame[ident] = Drop(v[1:3],v[3:5],v[5:7],v[7:9],bool(v[9]),
                            tuple(map(int,row[12:])) if v[9] else ())
    return frame


def ids(items):
    return " ".join(map(str,sorted(items)))


def analyze(frame, run, step, counts, bays, terminal):
    edges = {}
    alternatives = {}
    for i, drop in frame.items():
        if not drop.wait:
            continue
        assert drop.pos == drop.end and drop.goal != (-1,-1)
        counts["observations"] += 1
        options = choices(frame,i)
        down = [o for o in options.values() if 0 <= o[0] < drop.costs[0]]
        reason, required = classify(down)
        counts[reason] += 1
        if run <= 2 and step==1:
            for name, (cost,now,old,end) in options.items():
                bays.append(dict(run=run,drop=i,direction=name,cost=cost,lower=int(cost<drop.costs[0]),
                                 current=ids(now),history=ids(old),planned=ids(end)))
        if reason != "current":
            continue
        alternatives[i] = [{j for j in o[1] if frame[j].wait and frame[j].goal != drop.goal}
                           for o in down]
        if step == 500:
            for name, (cost, now, _, _) in options.items():
                if cost >= drop.costs[0]:
                    continue
                inactive = {j for j in now if frame[j].goal == (-1,-1)}
                terminal.append(dict(run=run,drop=i,x=drop.pos[0],y=drop.pos[1],direction=name,
                                     current=ids(now),inactive=ids(inactive)))
        counts["simultaneous"] += any(len(o[1])>=2 for o in down)
        counts["different"] += not required
        counts["single"] += len(required)==1
        counts["multiple"] += len(required)>1
        active = {j for j in required if frame[j].goal != (-1,-1)}
        other = {j for j in active if frame[j].goal != drop.goal}
        counts["same_goal"] += bool(active-other)
        counts["inactive"] += bool(required-active)
        counts["other_goal"] += bool(other)
        edges[i] = {j for j in other if frame[j].wait}
    members = cycle_members(edges)
    counts["cycle_steps"] += bool(members)
    counts["cycle_waits"] += len(members)
    group = closed_group(alternatives)
    assert members <= group
    counts["group_steps"] += bool(group)
    counts["group_peak"] = max(counts["group_peak"],len(group))
    return {(i,j) for i in members for j in edges[i] if j in members and i in edges.get(j,()) and i<j}


def process(stream, runs, folder):
    counts = defaultdict(Counter)
    spans, bays, terminal = [], [], []
    example = []
    last = {}
    rows = csv.reader(stream)
    next(rows)
    before = (0,0)
    for (run,step), group in groupby(rows,lambda r:(int(r[0]),int(r[1]))):
        assert (run,step)>before and run in runs
        before = run,step
        frame = parse(group)
        counts[run]["calls"] += 1
        counts[run]["commands"] += sum(d.wait or d.pos!=d.end for d in frame.values())
        pairs = analyze(frame,run,step,counts[run],bays,terminal)
        if runs[run]["layout"]=="new15_5" and 57<=step<=63:
            for i in (2,16,54):
                drop = frame[i]
                example.append(dict(run=run,variant=runs[run]["variant"],method=runs[run]["method"],
                                    step=step,drop=i,x=drop.pos[0],y=drop.pos[1],
                                    next_x=drop.end[0],next_y=drop.end[1]))
        for i,j in sorted(pairs):
            p = (run,i,j)
            if p not in last or last[p]["end"] != step-1:
                last[p] = dict(run=run,layout=runs[run]["layout"],variant=runs[run]["variant"],
                               method=runs[run]["method"],first=i,second=j,start=step,end=step,length=1)
                spans.append(last[p])
            else:
                last[p]["end"] = step
                last[p]["length"] += 1
            counts[run]["longest_pair"] = max(counts[run]["longest_pair"],last[p]["length"])
    assert all(counts[n]["longest_pair"]==50 for n in (1,2))
    assert {b["run"]:b["current"] for b in bays if b["drop"]==2 and b["direction"]=="up"}=={1:"",2:"3"}
    for r in (1,2):
        assert {(b["drop"],b["current"]) for b in bays if b["run"]==r and b["lower"]}=={(1,"2"),(2,"1")}
    save(folder/"bay_options.csv",bays)
    save(folder/"mutual_spans.csv",spans)
    save(folder/"last_step.csv",terminal)
    save(folder/"three_trace.csv",example)
    for row in terminal:
        counts[row["run"]]["inactive_at_limit"] |= int(bool(row["inactive"]))
    return counts


def summarize(runs, counts, folder):
    metrics = (*REASONS,"single","multiple","different","simultaneous","same_goal","inactive",
               "other_goal","cycle_steps","cycle_waits","group_steps","group_peak","longest_pair")
    records = []
    for n,r in runs.items():
        c = counts[n]
        assert int(r["commands"]) == c["commands"] and int(r["calls"]) == c["calls"]
        assert int(r["waits"]) == c["observations"] == sum(c[k] for k in REASONS)
        assert c["single"]+c["multiple"]+c["different"] == c["current"]
        assert r["special"]=="0" and r["inheritances"]=="0" and r["backtracks"]=="0"
        records.append(dict(r,**{k:c[k] for k in metrics}))
    save(folder/"details.csv",records)
    totals = []
    for method in ("basic","solo"):
        sample = [r for r in records if int(r["run"])>2 and r["method"]==method]
        cols = ("commands","waits",*metrics[:-2])
        totals.append(dict(method=method,inputs=len(sample),done=sum(int(r["finish"])>0 for r in sample),
                           with_cycle=sum(r["cycle_steps"]>0 for r in sample),
                           with_group=sum(r["group_steps"]>0 for r in sample),
                           with_multiple=sum(r["multiple"]>0 for r in sample),
                           with_pair4=sum(r["longest_pair"]>=4 for r in sample),
                           max_pair=max(r["longest_pair"] for r in sample),
                           **{k:sum(int(r[k]) for r in sample) for k in cols}))
    save(folder/"summary.csv",totals)
    paired = []
    solo = {key(r):r for r in records if r["method"]=="solo"}
    for r in records:
        if r["method"]!="basic" or int(r["run"])<=2:
            continue
        other = solo[key(r)]
        category = "completed"
        if r["finish"]=="-1":
            if r["cycle_steps"]:
                category = "cycle_seen"
            elif r["group_steps"]:
                category = "group_only"
            elif counts[int(r["run"])]["inactive_at_limit"]:
                category = "inactive_at_limit"
            else:
                category = "unclassified"
        paired.append(dict(layout=r["layout"],variant=r["variant"],basic=r["finish"],
                           solo=other["finish"],category=category,basic_group_steps=r["group_steps"],
                           solo_group_steps=other["group_steps"],basic_pair=r["longest_pair"],
                           solo_pair=other["longest_pair"]))
    save(folder/"paired.csv",paired)


def main(folder):
    tests()
    inputs = list(read(folder/"inputs.csv"))
    assert inputs==list(read(Path("yield_results/inputs.csv"))) and len(inputs)==64
    archive = {key(r):r["solo"] for r in read(Path("yield_results/outcomes.csv"))}
    data = list(read(folder/"runs.csv"))
    runs = {int(r["run"]):r for r in data}
    assert len(data)==130 and set(runs)==set(range(1,131))
    for method in ("basic","solo"):
        group = [r for n,r in runs.items() if n>2 and r["method"]==method]
        assert len(group)==64 and {key(r) for r in group}==archive.keys()
        if method=="solo":
            assert all(r["finish"]==archive[key(r)] for r in group)
    raw = folder/"states.csv"
    stream = raw.open() if raw.exists() else gzip.open(folder/"states.csv.gz","rt")
    with stream:
        counts = process(stream,runs,folder)
    summarize(runs,counts,folder)
    print("Verified two bays and 64 matched inputs per method.")


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Validation requires assertions")
    main(Path(sys.argv[1]))
