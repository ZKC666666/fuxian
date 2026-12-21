"""复核四组结果。旧布局与新布局分别统计，不将计时重复当成新输入。"""
from collections import defaultdict
from pathlib import Path
import sys

from evaluate_priority import read, save, key
from check_inheritance import BAYS, counts, observations, timing, compare

ARMS = ("basic", "solo", "inherit", "hybrid")


def inputs(folder):
    data = list(read(folder/"inputs.csv"))
    previous = list(read(Path("inheritance_results/inputs.csv")))
    assert data[:len(previous)] == previous and len(previous)==64
    assert len({key(r) for r in data})==len(data)
    old = {key(r) for r in previous}
    layouts = {}
    for r in data:
        n = int(r["n"])
        label = int(r["layout"].split("_")[-1])
        assert n in (9,12,15,25) and 0<=label<16
        assert (label<8)==(key(r) in old)
        assert len(r["outcomes"])==n
        assert layouts.setdefault((n,r["ports"]),r["layout"])==r["layout"]
    assert len(layouts)==64 and len({r["layout"] for r in data})==64
    return {key(r):int(r["n"]) for r in data},old


def read_rounds(folder,cases,arms):
    result = {c:{} for c in [*cases,*[(b,"bay") for b in BAYS]]}
    seen, times = set(),defaultdict(list)
    for row in read(folder/"runs.csv"):
        c,m,k = key(row),row["method"],int(row["round"])
        assert c in result and m in arms and 1<=k<=4 and (c,m,k) not in seen
        seen.add((c,m,k))
        assert int(row["n"])==cases.get(c,0)
        f = int(row["finish"])
        limit = 50 if c[1]=="bay" else 500
        assert (1<=f<=limit or f==-1) and result[c].setdefault(m,f)==f
        ns = list(map(int,row["ns"].split()))
        assert len(ns)==int(row["decisions"])<= (limit if f==-1 else f) and min(ns)>=0
        times[c,m].extend(ns)
    assert len(seen)==len(result)*len(arms)*4
    return result,times


def load_runs(folder,cases,old):
    archive = {key(r):r for r in read(Path("inheritance_results/outcomes.csv"))}
    result,times = read_rounds(folder,cases,ARMS)
    for c in result:
        if c in old or c[1]=="bay":
            for m in ARMS[:-1]:
                assert result[c][m]==int(archive[c][m]), (c,m)
    return result,times


def small(folder,results):
    moves = {}
    for row in read(folder/"bay_moves.csv"):
        index = (row["layout"],row["method"],int(row["step"]),int(row["id"]))
        assert index not in moves
        moves[index] = row
    for m in ARMS:
        promoted = m in ("inherit","hybrid")
        assert (moves["competition",m,1,3]["actual"]=="4/2")==promoted
        assert (moves["competition",m,1,2]["actual"]=="6/1")==promoted
        for bay in BAYS:
            f = results[bay,"bay"][m]
            assert max(k[2] for k in moves if k[:2]==(bay,m))==(50 if f<0 else f)
            if m=="hybrid":
                assert f==results[bay,"bay"]["inherit"]
        trace = [r for k,r in moves.items() if k[:2]==("stationary",m)]
        assert len(trace)=={"basic":50,"solo":12,"inherit":50,"hybrid":8}[m]
        assert (trace[-1]["actual"]=="5/2")== (m in ("solo","hybrid"))
    assert moves["failure","hybrid",1,2]["actual"]=="4/2"
    assert moves["chain","hybrid",7,1]["actual"]=="3/3"
    return moves


def decisions(folder,cases,events):
    raw = list(read(folder/"decisions.csv"))
    decisions = {(key(r),r["method"]):r for r in raw}
    assert len(raw)==len(decisions)==len(cases)*4
    metrics = {}
    for c in cases:
        for m in ARMS:
            d = decisions[c,m]
            if m in ("solo","basic"):
                assert int(d["edges"])==0
        d = decisions[c,"hybrid"]
        info = {k:int(d[k]) for k in ("immediate","immediate_found","fallback","fallback_found")}
        assert info["immediate_found"]<=info["immediate"] and info["fallback_found"]<=info["fallback"]
        assert info["immediate"]+info["fallback"]==int(d["searches"])
        assert len(events[c])==int(d["edges"])
        metrics[c] = dict(**info,**counts(events[c]))
    return metrics


def report(folder,cases,old,results,times,metrics):
    outcomes,summary,pairs,usage = [],[],[],[]
    for name,keys in (("old",[c for c in cases if c in old]),("new",[c for c in cases if c not in old])):
        for c in keys:
            outcomes.append(dict(sample=name,layout=c[0],variant=c[1],n=cases[c],
                                 **{m:results[c][m] for m in ARMS},**metrics[c]))
        for ref in ARMS[:-1]:
            pairs.append(dict(sample=name,**compare([results[c] for c in keys],ref,"hybrid")))
        for metric in metrics[keys[0]]:
            values = [metrics[c][metric] for c in keys]
            usage.append(dict(sample=name,metric=metric,inputs=sum(v>0 for v in values),total=sum(values)))
        subsets = {"all":keys,"common":[c for c in keys if min(results[c].values())>0],
                   "both_bfs":[c for c in keys if min(results[c]["solo"],results[c]["hybrid"])>0]}
        subsets.update({str(n):[c for c in keys if cases[c]==n] for n in (9,12,15,25)})
        for scope,subset in subsets.items():
            for m in ARMS:
                if scope=="both_bfs" and m not in ("solo","hybrid"): continue
                done = [results[c][m] for c in subset if results[c][m]>0]
                summary.append(dict(sample=name,scope=scope,method=m,total=len(subset),done=len(done),
                                    sum_steps=sum(done),**timing(t for c in subset for t in times[c,m])))
    save(folder/"outcomes.csv",outcomes)
    save(folder/"comparison.csv",pairs)
    save(folder/"summary.csv",summary)
    save(folder/"usage.csv",usage)


def main(folder):
    cases,old = inputs(folder)
    results,times = load_runs(folder,cases,old)
    events = observations(folder,results,small(folder,results),"hybrid")
    metrics = decisions(folder,cases,events)
    report(folder,cases,old,results,times,metrics)
    print(f"Verified {len(cases)} protocol inputs and four bay scenarios, four methods, four measured rounds.")


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions for validation")
    main(Path(sys.argv[1]))
