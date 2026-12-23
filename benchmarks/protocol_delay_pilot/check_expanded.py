"""补充对照与原定试验分开统计，按布局整组抽样。"""
from collections import defaultdict
from math import ceil
from pathlib import Path
import sys

from check_cycles import read, write, scenario, compare
from summarize_preview import mean_us, over, interval


def summarize(folder):
    primary={scenario(r):r for r in read(folder/"by_input.csv")}
    trials=defaultdict(dict)
    times=defaultdict(list)
    timed=folder.name!="old"
    for r in read(folder/"expanded.csv"):
        k,m=scenario(r),r["method"]
        t=times[k,m]
        assert len(t)==r.pop("round")
        samples=list(map(int,r.pop("cycles_ns").split()))
        if timed:
            assert len(samples)==(500 if r["finish"]==-1 else r["finish"])
        t.append(samples)
        if m in "RY" or not r["changed"]:
            assert primary[k][m if m in "RY" else "R"]==r["finish"]
        assert trials[k].setdefault(m,r)==r
    expected=set("RNYW" if timed else "NW")
    assert trials.keys()==primary.keys()
    assert all(set(row)==expected for row in trials.values())
    assert all(len(t)==(2 if timed else 1) for t in times.values())
    groups=defaultdict(list)
    combined=[]
    for k,r in primary.items():
        for m in "RSPY":
            trials[k].setdefault(m,{"finish":r[m]})
        groups["all"].append(k)
        groups[k[3]].append(k)
        groups[k[0].split("_")[0]].append(k)
        if r["R"]<0:
            groups["failed"].append(k)
        combined.append(dict(r,N=trials[k]["N"]["finish"],W=trials[k]["W"]["finish"]))
    write(folder/"combined.csv",combined)
    summaries=[]
    paired=[]
    for name,keys in groups.items():
        for m in sorted(expected):
            rows=[trials[k][m] for k in keys]
            positive=[r["finish"] for r in rows if r["finish"]>0]
            cycles=sorted(t for k in keys for run in times[k,m] for t in run)
            summaries.append(dict(group=name,method=m,total=len(rows),completed=len(positive),steps=sum(positive),
                                  changed=sum(r["changed"]>0 for r in rows),
                                  mean_us=mean_us(cycles) if cycles else "",
                                  p99_us=cycles[ceil(.99*len(cycles))-1]/1000 if cycles else "",
                                  over=over(cycles) if cycles else "",
                                  ms_per_run=round(sum(cycles)/len(keys)/2e6,3) if cycles else ""))
        for ref,m in ("RN","RW","SN","YN","YW","NW"):
            comparison=compare(keys,ref,m,trials)
            if name=="all" and folder.name!="focus":
                pairs=[(k,trials[k][ref]["finish"],trials[k][m]["finish"]) for k in keys]
                lo,hi=interval([p for p in pairs if min(p[1:])>0])
            else:
                lo,hi="",""
            paired.append(dict(group=name,**comparison,lo=lo,hi=hi))
    write(folder/"expanded_summary.csv",summaries)
    write(folder/"expanded_pairs.csv",paired)
    return trials


def main(root):
    focus=summarize(root/"focus")
    old=summarize(root/"old")
    for k,r in focus.items():
        for m in "NW":
            assert old[k][m]==r[m]
    extra=list(read(root/"focus"/"additional.csv"))
    assert all(focus[scenario(r)]["W"]["finish"]==r["W"] for r in extra)
    summarize(root/"fresh")
    print("Verified expanded neighborhood results.")


if __name__=="__main__":
    main(Path(sys.argv[1]))
