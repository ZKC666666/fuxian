"""复核 N 一致性、逐步对照、末段位置重复和控制步开销。"""
from collections import defaultdict
from math import ceil
from pathlib import Path
import sys

from audit_stalls import points, suffix
from check_impact import read, write
from check_prediction import case
from freeze_prediction import SIZES, verify
from summarize_preview import mean_us, over, interval


def path(folder, k, method, prefix=0):
    return folder/("_".join(map(str, (*k,method,prefix)))+".csv")


def audit_focus(inputs, root):
    folder = root/"focus"
    original = list(read(inputs/"normal"/"diagnostic"/"pulses.csv"))
    k = case(original[0])
    traces = {(m,p):list(read(path(folder,k,m,p))) for m in "ABCD" for p in (0,61)}
    assert len(original) == 500 and traces["A",0] == traces["A",61] == original
    assert suffix([points(r["positions"]) for r in original]) == (61,24)
    assert all(traces[m,61][:61] == original[:61] for m in "ABCD")
    events = defaultdict(list)
    for e in read(folder/"events.csv"):
        events[e["method"],e["prefix"]].append(e)
    report = []
    for r in read(folder/"runs.csv"):
        m,p = r["method"],r["prefix"]
        seq = traces[m,p]
        interventions = events[m,p]
        assert r["tries"] == len(interventions)
        assert r["changed"] == sum(e["changes"] for e in interventions)
        assert len(seq) == (500 if r["finish"]<0 else r["finish"])
        first = next((a["tick"] for a,b in zip(original,seq) if a["moves"]!=b["moves"]),0)
        report.append(dict(method=m,prefix=p,finish=r["finish"],first_difference_A=first,
                           first_trigger=interventions[0]["tick"] if interventions else 0,
                           tries=len(interventions),changes=r["changed"]))
    assert len(report)==8
    write(folder/"comparison.csv",report)
    # Check the observed time shift using all commands, positions and operation events.
    late = traces["B",61]
    early = traces["D",61]
    assert late == traces["B",0] == traces["C",0] == traces["C",61]
    t = events["B",61][0]["tick"]
    u = events["D",61][0]["tick"]
    assert t-u == len(late)-len(early) == 24
    segment = []
    for a,b in zip(late[t-1:],early[u-1:]):
        assert a["tick"]-b["tick"]==24
        assert all(a[f]==b[f] for f in ("moves","positions","starts","completions"))
        if a["tick"] <= events["B",61][0]["end"]:
            pos = points(a["positions"])
            segment.append(dict(tick_BC=a["tick"],tick_D=b["tick"],x7=pos[7][0],y7=pos[7][1],
                                x21=pos[21][0],y21=pos[21][1]))
    write(folder/"escape.csv",segment)
    print("500-step A and time-shifted recovery verified")


def load_batch(inputs,folder):
    reference = {case(r):r for r in read(inputs/folder.name/"runs.csv")}
    rows = defaultdict(dict)
    for i,r in enumerate(read(folder/"runs.csv")):
        k,m = case(r),r["method"]
        assert k in reference and m not in rows[k]
        assert r["prefix"]==0 and r["order"]==i%4+1 and m=="ABCD"[(i//4+i%4)%4]
        assert r["wave"]==reference[k]["wave"]
        if m=="A":
            assert (r["finish"],r["tries"])==(reference[k]["N"],reference[k]["tries"])
        assert r["finish"]==-1 or 1<=r["finish"]<=500
        ns = list(map(int,r["cycles_ns"].split()))
        assert len(ns)==(500 if r["finish"]<0 else r["finish"]) and min(ns)>=0
        r["ns"]=ns
        if r["finish"]<0:
            assert len(list(read(path(folder,k,m))))==500
        rows[k][m]=r
    assert rows.keys()==reference.keys() and all(set(v)==set("ABCD") for v in rows.values())
    return rows


def summarize(data,folder,pooled=False):
    results=[]
    groups=defaultdict(list)
    for k in data:
        labels=("all",) if pooled else ("all",k[0].split("_")[0],k[3])
        for label in labels:
            groups[label].append(k)
    for label,keys in groups.items():
        for m in "ABCD":
            records=[data[k][m] for k in keys]
            pairs=[(k,data[k]["A"]["finish"],data[k][m]["finish"]) for k in keys]
            common=[p for p in pairs if min(p[1:])>0]
            saved=sum(a-b for k,a,b in common)
            base=sum(a for k,a,b in common)
            lo,hi=interval(common) if not pooled and label=="all" and m!="A" else ("","")
            ns=sorted(t for r in records for t in r["ns"])
            results.append(dict(group=label,method=m,cases=len(keys),
                done=sum(r["finish"]>0 for r in records),common=len(common),base=base,
                saved=saved,pct=round(saved*100/base,4),lo=lo,hi=hi,
                faster=sum(a>b for k,a,b in common),same=sum(a==b for k,a,b in common),
                slower=sum(a<b for k,a,b in common),rescued=sum(a<0<b for k,a,b in pairs),
                lost=sum(b<0<a for k,a,b in pairs),tries=sum(r["tries"] for r in records),
                changed=sum(r["changed"] for r in records),mean_us=mean_us(ns),
                p99_us=ns[ceil(.99*len(ns))-1]/1000,over=over(ns)))
    write(folder/"summary.csv",results)
    if pooled:
        return
    print(folder.name,len(data),"cases, A matched archived N")
    for k,arms in data.items():
        for m,r in arms.items():
            if r["finish"]<0:
                trace=list(read(path(folder,k,m)))
                start,period=suffix([points(row["positions"]) for row in trace])
                print("timeout",k,m,"suffix",start,period,"triggers",r["tries"])


if __name__=="__main__":
    inputs,root=map(Path,sys.argv[1:3])
    verify(inputs)
    audit_focus(inputs,root)
    pooled={}
    for group in sys.argv[3:] or SIZES:
        batch=load_batch(inputs,root/group)
        assert pooled.keys().isdisjoint(batch)
        pooled.update(batch)
        summarize(batch,root/group)
    if len(sys.argv)==3:
        summarize(pooled,root,pooled=True)
