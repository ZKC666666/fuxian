"""重新配对干预前后真实轨迹。当前在途状态与事后分析分开处理。"""
from collections import defaultdict
from itertools import groupby
from types import SimpleNamespace
from sys import argv
from check_impact import read, write
from check_site_replay import ROOT, key
from conflict_features import features, point
from order_effects import arrivals, effect
from spacing_links import propagation
from trace_effects import Route
from verify_propagation import ROOT_DIR, verify


def decode(row, log, n, index):
    assert key(row)==key(log) and row["index"]==index and row["finish"]==log["finish"]
    times=arrivals(log,n)
    if row["finish"]<0:
        assert not row["routes"]
        return None
    routes=[Route.decode(raw) for raw in row["routes"].split()]
    assert [r.arrival for r in routes]==times
    return SimpleNamespace(routes=routes)


def snapshot(routes,t):
    return {d:(r.point(t-1),r.target) for d,r in enumerate(routes,1)
            if r.issued<=t<=r.arrival and r.path}


def collect(group, samples):
    folder=ROOT_DIR/group
    if group=="order":
        for name in ("baseline.csv","events.csv"):
            assert (folder/name).read_text(encoding="utf8")== (ROOT/"order_results"/name).read_text(encoding="utf8")
    bases={key(r):r for r in read(folder/"baseline.csv")}
    assert bases.keys()==samples.keys()
    events=defaultdict(list)
    for row in read(folder/"events.csv"):
        events[key(row)].append(row)
    assert set(events)<=set(bases)
    seen=set()
    cases=[]
    traces=[]
    for k,items in groupby(read(folder/"paths.csv"),key):
        assert k not in seen
        seen.add(k)
        plain=bases[k]
        n=plain["n"]
        assert n==samples[k]["n"] and len(events[k])==plain["choices"]
        plain["times"]=arrivals(plain,n)
        ref=decode(next(items),plain,n,0)
        if ref is None:
            raise ValueError("baseline incomplete, cannot identify prior state")
        by_tick={}
        pairs=set()
        for i,row in enumerate(events[k],1):
            assert row["index"]==i
            test=decode(next(items),row,n,i)
            t=row["tick"]
            if t not in by_tick:
                by_tick[t]=snapshot(ref.routes,t)
            signals=features(row,n,by_tick[t])
            pair=tuple(sorted((row["a"],row["b"])))
            result=effect(n,plain,row)
            result.update(signals,first_pair=int(pair not in pairs))
            pairs.add(pair)
            cases.append(result)
            if test is None:
                continue
            for label,run in (("base",ref),("alt",test)):
                for x in ("a","b"):
                    assert run.routes[row[x]-1].point(t)==point(row[label+"_"+x])
            traces.append(dict(layout=k[0],variant=k[1],level=k[2],index=i,**propagation(ref,test,result,n)))
        assert next(items,None) is None
        if len(seen)%128==0:
            print(group,len(seen),len(traces),flush=True)
    assert seen==set(bases)
    if group=="order":
        assert len(cases)==13666 and sum(r["gain"]>=10 for r in cases)==817
    fields=max(cases,key=len)
    write(folder/"features.csv",[{name:r.get(name,"") for name in fields} for r in cases])
    write(folder/"links.csv",traces)


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("Assertions must be enabled")
    samples=verify()
    for group in argv[1:] or samples:
        collect(group,samples[group])
