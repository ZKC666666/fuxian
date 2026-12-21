"""核对继承记录、三个策略的历史对照与计时。事件按第一个计时轮统计。"""
from collections import Counter, defaultdict
import csv
from itertools import groupby
from math import ceil
from pathlib import Path
from statistics import mean
import sys

from evaluate_priority import read, save, key
from check_dependencies import analyze, blockers, parse

METHODS = ("basic", "solo", "inherit")
BAYS = ("two", "chain", "fixed", "failure")


def load(folder):
    old = Path("dependency_results")
    inputs = list(read(folder/"inputs.csv"))
    assert inputs == list(read(old/"inputs.csv")) and len(inputs)==64
    reference = {key(r):r for r in read(old/"paired.csv")}
    cases = {key(r):int(r["n"]) for r in inputs}
    assert reference.keys()==cases.keys()
    outcomes = {c:{} for c in [*cases,*[(b,"bay") for b in BAYS]]}
    times = defaultdict(list)
    seen = set()
    for r in read(folder/"runs.csv"):
        c,m,n = key(r),r["method"],int(r["round"])
        assert c in outcomes and m in METHODS and n in (1,2,3)
        assert (c,m,n) not in seen and int(r["n"])==cases.get(c,0)
        seen.add((c,m,n))
        f = int(r["finish"])
        assert outcomes[c].setdefault(m,f)==f
        if m!="inherit" and c in cases:
            assert f==int(reference[c][m]), (c,m)
        durations = list(map(int,r["ns"].split()))
        assert min(durations)>=0 and len(durations)==int(r["decisions"])
        assert len(durations) <= (f if f>0 else 50 if c[1]=="bay" else 500)
        times[c,m].extend(durations)
    assert len(seen)==68*3*3
    return cases,outcomes,times


def verify_bays(folder,results):
    moves = {}
    for r in read(folder/"bay_moves.csv"):
        k = (r["layout"],r["method"],int(r["step"]),int(r["id"]))
        assert k not in moves
        moves[k] = r
    for m in METHODS:
        promoted = m=="inherit"
        assert (moves["competition",m,1,3]["actual"]=="4/2")==promoted
        assert (moves["competition",m,1,2]["actual"]=="6/1")==promoted
        for bay in BAYS:
            f = results[bay,"bay"][m]
            assert (f>0)==(promoted and bay!="fixed")
            assert max(k[2] for k in moves if k[:2]==(bay,m))==(50 if f<0 else f)
    failed = moves["failure","inherit",1,2]
    assert failed["planned"]=="4/1" and failed["actual"]=="4/2"
    assert moves["chain","inherit",1,3]["actual"]=="5/1"
    assert moves["chain","inherit",4,2]["actual"]=="4/2"
    assert moves["chain","inherit",7,1]["actual"]=="3/3"
    return moves


def observations(folder,results,moves,method="inherit"):
    events = defaultdict(list)
    assigned = set()
    for r in read(folder/"events.csv"):
        c = key(r)
        step,depth = int(r["step"]),int(r["depth"])
        assert c in results and depth in (1,2)
        assert (c,step,r["receiver"]) not in assigned
        assigned.add((c,step,r["receiver"]))
        assert (r["root"]==r["requester"])==(depth==1)
        assert r["requester"]!=r["receiver"] and r["from"]!=r["proposed"]
        if c[1]=="bay":
            move = moves[c[0],method,step,int(r["receiver"])]
            assert all(move[k]==r[k] for k in ("from","planned","actual"))
        else:
            assert r["planned"]==r["actual"]
        end = results[c][method]
        assert not int(r["entered"]) or step<int(r["entered"])<=(end if end>0 else 500)
        events[c].append(r)
    for rows in events.values():
        for r in rows:
            if r["depth"]=="2":
                assert any(t["step"]==r["step"] and t["root"]==r["root"] and t["receiver"]==r["requester"]
                           and t["depth"]=="1" for t in rows)
    return events


def counts(rows):
    moved = [r for r in rows if r["actual"]==r["proposed"]]
    changed = [r for r in moved if r["actual"]!=r["baseline"]]
    entries = {(key(r),r["requester"],r["entered"]) for r in changed if int(r["entered"])}
    return dict(edges=len(rows),second=sum(r["depth"]=="2" for r in rows),
                moved=len(moved),changed=len(changed),distinct_entries=len(entries))


def timing(times):
    t = sorted(times)
    over = sum(x>250000 for x in t)
    return dict(calls=len(t),mean_us=round(mean(t)/1000,3),p95_us=t[ceil(.95*len(t))-1]/1000,
                over=over,over_pct=round(100*over/len(t),3),max_us=t[-1]/1000)


def compare(results,ref,method="inherit"):
    pairs = [(v[ref],v[method]) for v in results]
    delta = [a-b for a,b in pairs if min(a,b)>0]
    return dict(reference=ref,recovered=sum(a<0<b for a,b in pairs),lost=sum(b<0<a for a,b in pairs),
                both_timeout=sum(max(a,b)<0 for a,b in pairs),matched=len(delta),
                faster=sum(d>0 for d in delta),tied=delta.count(0),slower=sum(d<0 for d in delta),
                saved=sum(delta))


def audit_timeouts(folder, results):
    manifest = {int(r["run"]):r for r in read(folder/"audit.csv")}
    assert len(manifest)==64 and {key(r) for r in manifest.values()}=={c for c in results if c[1]!="bay"}
    for r in manifest.values():
        assert int(r["finish"])==results[key(r)]["inherit"]
    summary, options = [], []
    paths = defaultdict(dict)
    for row in read(folder/"frozen_paths.csv"):
        path = [tuple(map(int,p.split("/"))) for p in row["path"].split()]
        assert len(path)==int(row["length"])+1
        paths[int(row["run"])][int(row["drop"])]=path
    with (folder/"limit_states.csv").open() as f:
        rows = csv.reader(f)
        next(rows)
        for n, group in groupby(rows,lambda r:int(r[0])):
            meta = manifest[n]
            frame = parse(group)
            assert set(paths[n])=={i for i,d in frame.items() if d.wait}
            for i,path in paths[n].items():
                assert path[0]==frame[i].pos
                if len(path)>1:
                    assert path[-1]==frame[i].goal
                for p,q in zip(path,path[1:]):
                    assert abs(p[0]-q[0])+abs(p[1]-q[1])==1
                    assert not blockers(q,frame,i,0) and not blockers(q,frame,i,1)
            stats = Counter()
            pairs = analyze(frame,n,500,stats,[],options)
            summary.append(dict(**meta,waits=stats["observations"],current=stats["current"],
                                detours=sum(len(p)>1 for p in paths[n].values()),
                                pairs=" ".join(f"{a}-{b}" for a,b in sorted(pairs)),
                                closed=stats["group_peak"],inactive=stats["inactive"],
                                shared=stats["same_goal"],multiple=stats["multiple"]))
    assert {key(r) for r in summary}=={key(r) for r in manifest.values() if r["finish"]=="-1"}
    save(folder/"timeouts.csv",summary)
    save(folder/"blocked_directions.csv",options)


def main(folder):
    cases,results,times = load(folder)
    moves = verify_bays(folder,results)
    events = observations(folder,results,moves)
    if (folder/"audit.csv").exists():
        audit_timeouts(folder,results)
    save(folder/"outcomes.csv",[dict(layout=c[0],variant=c[1],n=cases.get(c,0),**v,**counts(events[c]))
                                for c,v in results.items()])
    save(folder/"comparison.csv",[compare([results[c] for c in cases],m) for m in METHODS[:2]])
    groups = {"all":list(cases),"common":[c for c in cases if min(results[c].values())>0]}
    groups.update({str(n):[c for c in cases if cases[c]==n] for n in (9,12,15,25)})
    groups.update({b:[(b,"bay")] for b in BAYS})
    summary = []
    for scope,keys in groups.items():
        for m in METHODS:
            finished = [results[c][m] for c in keys if results[c][m]>0]
            measurements = [x for c in keys for x in times[c,m]]
            summary.append(dict(scope=scope,method=m,total=len(keys),done=len(finished),
                                sum_steps=sum(finished),**timing(measurements)))
    save(folder/"summary.csv",summary)
    all_events = [r for c in cases for r in events[c]]
    totals = counts(all_events)
    save(folder/"transfers.csv",[dict(**totals,inputs=len(cases),
         **{"cases_"+k:sum(counts(events[c])[k]>0 for c in cases) for k in totals})])
    print("Verified 612 timed runs and both historical controls.",totals)
    print("Inputs with transfers, 2nd link, changed action, entry:",
          *(sum(counts(events[c])[metric]>0 for c in cases)
            for metric in ("edges","second","changed","distinct_entries")))


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions for validation")
    main(Path(sys.argv[1]))
