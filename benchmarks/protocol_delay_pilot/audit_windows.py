"""对齐第十一阶段预演，分开统计路径变化、得分变化、实际改选及实时开销。"""
from collections import defaultdict
from math import ceil
from pathlib import Path
import sys

from audit_stalls import diagnose, trace_key
from check_impact import read, write
from check_site_replay import ROOT, key
from summarize_preview import interval, mean_us, over

ARCHIVE = ROOT/"preview_results"


def check_baseline(folder):
    reference = {key(r):r for r in read(ARCHIVE/"runs.csv") if r["method"]=="B" and r["round"]==0}
    base = list(read(folder/"baseline.csv"))
    assert len(reference)==len(base)==len({key(r) for r in base})==896
    for r in base:
        assert all(reference[key(r)][f]==r[f] for f in ("commands","finish","waits"))
    return reference


def windows(folder):
    reference = check_baseline(folder)
    old = {(*key(r),r["operation"]):r for r in read(ARCHIVE/"scores.csv") if r["method"]=="E"}
    groups = defaultdict(list)
    seen = set()
    for r in read(folder/"windows.csv"):
        token = (*key(r),r["op"])
        assert token not in seen
        seen.add(token)
        sample = old[token]
        assert sample["chosen"] == r["base"] and sample["tick"] == r["tick"]
        costs = {int(i):list(map(int,s.split("/"))) for i,s in
                 (item.split("=") for item in r["losses"].split())}
        assert all(len(v)==12 and min(v)>=0 for v in costs.values())
        assert " ".join(f"{i}={v[2]}" for i,v in costs.items())==sample["losses"]
        selected = list(map(int,r["selected"].split()))
        assert len(selected)==12 and selected[2]==r["base"] and set(selected)<=costs.keys()
        spread = [len(set(v))>1 for v in zip(*costs.values())]
        changed = [s!=r["base"] for s in selected]
        assert all(not change or diff for change,diff in zip(changed,spread))
        group = "first" if r["tick"]==3 else "retry"
        groups[group].append((r["first_move_difference"],spread,changed,r["gap"]<=2))
    assert old.keys()==seen and len(seen)==sum(r["decisions"] for r in reference.values())
    rows=[]
    for group,samples in groups.items():
        for i in range(12):
            rows.append(dict(stage=group,depth=i+1,total=len(samples),
                paths_by=sum(0<first<=i+1 for first,_,_,_ in samples),
                spread_here=sum(s[i] for _,s,_,_ in samples),
                spread_by=sum(any(s[:i+1]) for _,s,_,_ in samples),
                changed_here=sum(c[i] for _,_,c,_ in samples),
                changed_by=sum(any(c[:i+1]) for _,_,c,_ in samples),
                would_trigger=sum(g for *_,g in samples),
                kept_changes=sum(c[i] and g for _,_,c,g in samples)))
    write(folder/"depth.csv",rows)


def check_swaps(folder):
    grouped=defaultdict(list)
    for row in read(folder/"swaps.csv"):
        assert row["original"]!=row["replacement"]
        grouped[trace_key(row)].append(row)
    assert len(grouped)==8 and sum(map(len,grouped.values()))==72
    summary=[]
    for k,items in grouped.items():
        success=[r for r in items if r["finish"]>0]
        best=min(success,key=lambda r:r["finish"])
        summary.append(dict(**best,tries=len(items),completed=len(success)))
    write(folder/"swap_summary.csv",summary)


def check_stress(folder):
    old={key(r):r for r in read(ARCHIVE/"by_input.csv") if -1 in r.values()}
    stress={trace_key(r):r for r in read(folder/"stress.csv")}
    assert len(stress)==32
    for k,r in old.items():
        for m in "BDGH":
            result=stress[(*k,m)]
            if m in "BD":
                assert result["finish"]==r[m]
    # Check the exact B-prefix windows of the operations which timed out.
    blocked={(key(t),t["op"]) for t in read(folder/"targets.csv")
             if t["method"]=="B" and t["arrival"]==0}
    matched=[]
    for r in read(folder/"windows.csv"):
        if (key(r),r["op"]) not in blocked:
            continue
        assert r["tick"]==3
        losses=[int(v) for item in r["losses"].split() for v in item.split("=")[1].split("/")]
        matched.append(dict(layout=r["layout"],variant=r["variant"],level=r["level"],
                            op=r["op"],base=r["base"],gap=r["gap"],max_loss=max(losses)))
    assert len(matched)==len(blocked)==10
    write(folder/"failed_windows.csv",matched)


def trials(folder):
    old={key(r):r for r in read(ARCHIVE/"by_input.csv")}
    first={}
    records=defaultdict(dict)
    times=defaultdict(list)
    for r in read(folder/"timing.csv"):
        k,m=key(r),r["method"]
        assert 40<=int(k[0].split("_")[1])<48 and m in "BDGH"
        if m in "BD":
            assert r["finish"]==old[k][m]
        wave=r["wave"]
        assert first.setdefault((k[0],k[2],m),wave)==wave
        cycles=list(map(int,r.pop("cycles").split()))
        placement=list(map(int,r.pop("placement").split()))
        assert len(cycles)==len(placement)==(500 if r["finish"]<0 else r["finish"])
        assert all(0<=p<=t for p,t in zip(placement,cycles))
        assert 0<=r["changed"]<=r["triggered"]<=r["decisions"]
        assert r.pop("round")==len(times[k,m])
        times[k,m].append((cycles,placement))
        assert records[k].setdefault(m,r)==r
    assert len(records)==192 and len(first)==384
    assert all(set(v)==set("BDGH") for v in records.values()) and all(len(v)==2 for v in times.values())
    return records,times


def summary(folder):
    records,times=trials(folder)
    rows=[]
    contrasts=[]
    groups=defaultdict(list)
    for k in records:
        groups["all"].append(k)
        groups[k[0].split("_")[0]].append(k)
    for name,keys in groups.items():
        for m in "BDHG":
            runs=[records[k][m] for k in keys]
            steps=[r["finish"] for r in runs if r["finish"]>0]
            sample=[s for k in keys for s in times[k,m]]
            cycles=sorted(t for c,_ in sample for t in c)
            rows.append(dict(group=name,method=m,inputs=len(keys),completed=len(steps),steps=sum(steps),
                decisions=sum(r["decisions"] for r in runs),triggered=sum(r["triggered"] for r in runs),
                changed=sum(r["changed"] for r in runs),mean_us=mean_us(cycles),
                p99_us=cycles[ceil(.99*len(cycles))-1]/1000,over_pct=over(cycles),
                placement_us=mean_us([p[2] for _,p in sample]),step3_us=mean_us([c[2] for c,_ in sample]),
                step3_over=over([c[2] for c,_ in sample]),ms_per_run=round(sum(cycles)/len(sample)/1e6,3)))
        for ref,alt in ["BH","BG","HG","DG","DH"]:
            all_pairs=[(k,records[k][ref]["finish"],records[k][alt]["finish"]) for k in keys]
            pairs=[p for p in all_pairs if min(p[1:])>0]
            gain=sum(a-b for _,a,b in pairs)
            lo,hi=interval(pairs) if name=="all" else ("","")
            contrasts.append(dict(group=name,method=alt,ref=ref,common=len(pairs),saved=gain,
                pct=round(100*gain/sum(a for _,a,_ in pairs),3),lo=lo,hi=hi,
                wins=sum(a>b for _,a,b in pairs),ties=sum(a==b for _,a,b in pairs),
                losses=sum(a<b for _,a,b in pairs),lost=sum(a>0>b for _,a,b in all_pairs),
                rescued=sum(a<0<b for _,a,b in all_pairs)))
    write(folder/"summary.csv",rows)
    write(folder/"paired.csv",contrasts)
    write(folder/"by_input.csv",[dict(layout=k[0],variant=k[1],level=k[2],
          **{m:r[m]["finish"] for m in "BDHG"}) for k,r in records.items()])


if __name__=="__main__":
    destination=Path(sys.argv[1])
    diagnose(destination)
    check_swaps(destination)
    windows(destination)
    check_stress(destination)
    summary(destination)
    print("Validated 48 replays, 72 swaps, 896 baseline runs and 1536 timed runs.")
