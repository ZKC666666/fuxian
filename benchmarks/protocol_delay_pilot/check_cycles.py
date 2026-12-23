"""核对原版、单滴 BFS、局部等待和短让行的逐输入结果。"""
from collections import defaultdict
from math import ceil
from pathlib import Path
import sys

from check_impact import read, write
from check_site_replay import ROOT, key, ports
from summarize_preview import mean_us, over

OLD=ROOT/"preview_results"
AUDIT=ROOT/"audit_results"
METHODS="RSPY"


def scenario(r):
    return (*key(r),r["site"])


def check_inputs(folder, count):
    rows=list(read(folder/"inputs.csv"))
    assert len(rows)==len({key(r) for r in rows})==count
    archive={key(r):r for r in read(OLD/"inputs.csv")}
    layouts={}
    for r in rows:
        if count!=192:
            assert all(archive[key(r)][f]==v for f,v in r.items())
        cells=frozenset(ports(r).values())
        assert len(cells)==2*r["n"]
        assert layouts.setdefault(r["layout"],cells)==cells
    if count==192:
        existing={frozenset(ports(r).values()) for r in archive.values()}
        assert len(layouts)==len(set(layouts.values()))==32
        assert not existing.intersection(layouts.values())
    return {key(r) for r in rows}


def load(folder, count):
    inputs=check_inputs(folder,count)
    archive={(*key(r),r["method"]):r for r in read(OLD/"runs.csv")
             if r["method"] in "BC" and r["round"]==0}
    data=defaultdict(dict)
    times=defaultdict(list)
    waves={}
    for row in read(folder/"runs.csv"):
        k,m=scenario(row),row["method"]
        assert key(row) in inputs and m in METHODS and row["site"] in "BC"
        assert row["finish"]==-1 or 0<row["finish"]<=500
        if count!=192 and m=="R":
            assert all(archive[k][f]==row[f] for f in ("finish","commands","waits"))
        signal=(row["layout"],row["level"],row["site"])
        assert waves.setdefault(signal,row["wave"])==row["wave"]
        sample=times[k,m]
        assert row.pop("round")==len(sample)
        cycles=list(map(int,row.pop("cycles_ns").split()))
        if count!=896:
            assert len(cycles)==(500 if row["finish"]<0 else row["finish"])
            assert min(cycles)>=0
        sample.append(cycles)
        assert data[k].setdefault(m,row)==row
    assert len(data)==count*2 and all(set(v)==set(METHODS) for v in data.values())
    assert all(len(t)==(1 if count==896 else 2) for t in times.values())
    events=defaultdict(list)
    for row in read(folder/"events.csv"):
        k,m=scenario(row),row["method"]
        assert 2<=row["period"]<=12 and len(row["ids"].split())>=2
        assert not row["requester"] or m=="Y"
        if row["complete"]:
            assert row["end"]-row["tick"]+1==row["length"]
        events[k,m].append(row)
    for k,group in data.items():
        for m,r in group.items():
            assert len(events[k,m])==r["groups"]
            if not r["changed_ticks"]:
                assert r["first_change"]==0
                assert all(group["R"][f]==r[f] for f in ("finish","commands","waits"))
    return data,times,events


def metrics(items,method,data,times,events):
    runs=[data[k][method] for k in items]
    paths=[e for k in items for e in events[k,method]]
    cycles=sorted(t for k in items for seq in times[k,method] for t in seq)
    return dict(method=method,total=len(items),done=sum(r["finish"]>0 for r in runs),
                steps=sum(r["finish"] for r in runs if r["finish"]>0),
                detected=sum(r["groups"]>0 for r in runs),
                altered=sum(r["changed_ticks"]>0 for r in runs),
                alerts=len(paths),no_path=sum(not e["mover"] for e in paths),
                solo=sum(e["mover"]>0 and not e["requester"] for e in paths),
                yields=sum(e["requester"]>0 for e in paths),
                complete=sum(e["complete"] for e in paths),
                mean_us=mean_us(cycles) if cycles else "",
                p99_us=cycles[ceil(len(cycles)*.99)-1]/1000 if cycles else "",
                over=over(cycles) if cycles else "")


def compare(items,ref,m,data):
    all_pairs=[(data[k][ref]["finish"],data[k][m]["finish"]) for k in items]
    good=[(x,y) for x,y in all_pairs if min(x,y)>0]
    gain=sum(x-y for x,y in good)
    return dict(method=m,ref=ref,common=len(good),saved=gain,
                pct=round(100*gain/sum(x for x,_ in good),4) if good else "",
                wins=sum(x>y for x,y in good),ties=sum(x==y for x,y in good),
                losses=sum(x<y for x,y in good),rescued=sum(x<0<y for x,y in all_pairs),
                new_timeout=sum(x>0>y for x,y in all_pairs))


def report(folder,count):
    data,times,events=load(folder,count)
    groups=defaultdict(list)
    results=[]
    for k,methods in data.items():
        groups["all"].append(k)
        groups[k[3]].append(k)
        groups[k[0].split("_")[0]].append(k)
        if methods["R"]["finish"]<0:
            groups["failed"].append(k)
        results.append(dict(zip(("layout","variant","level","site"),k),
                            **{m:methods[m]["finish"] for m in METHODS}))
    write(folder/"by_input.csv",results)
    write(folder/"summary.csv",[dict(group=name,**metrics(items,m,data,times,events))
           for name,items in groups.items() for m in METHODS])
    write(folder/"paired.csv",[dict(group=name,**compare(items,a,b,data))
           for name,items in groups.items() for a,b in ("RS","RP","RY","SP","PY","SY")])
    return data


def diagnose(folder,data):
    ref=[r for r in read(AUDIT/"pulses.csv") if r["method"] in "BC"]
    assert ref==list(read(folder/"pulses.csv"))
    attempts=list(read(folder/"attempts.csv"))
    transfers=list(read(folder/"transfers.csv"))
    rows=[]
    for r in read(AUDIT/"stalls.csv"):
        if r["method"] not in "BC":
            continue
        k=(*key(r),r["method"])
        ids=set(map(int,r["remaining"].split()))
        # First command whose starting positions belong to the repeating suffix.
        start=r["local_start"]+1
        a=[x for x in attempts if scenario(x)==k and x["tick"]>=start and x["id"] in ids]
        t=[x for x in transfers if scenario(x)==k and x["tick"]>=start and x["root"] in ids]
        rows.append(dict(layout=k[0],variant=k[1],level=k[2],site=k[3],from_tick=start,
                         cycle=sum(x["cycle"] for x in a),stalled=sum(x["stalled"] for x in a),
                         early=sum(x["early"] for x in a),target_blocked=sum(x["length"]<0 for x in a),
                         searched=sum(x["length"]>=0 for x in a),found=sum(x["length"]>0 for x in a),
                         transfers=len(t),depth2=sum(x["depth"]==2 for x in t),
                         executed=sum(x["executed"] for x in t),
                         cleared=sum(x["executed"] and x["clearance"]>=2 for x in t)))
    assert len(rows)==8
    write(folder/"causes.csv",rows)
    if (folder/"sensitivity.csv").exists():
        extra={(scenario(r),r["method"]):r["finish"] for r in read(folder/"sensitivity.csv")}
        assert len(extra)==64 and all(extra[k,"Y"]==v["Y"]["finish"] for k,v in data.items())
        write(folder/"additional.csv",[dict(zip(("layout","variant","level","site"),k),
               **{m:extra[k,m] for m in "TWKY"}) for k in data])


def check(root):
    focus=report(root/"focus",8)
    diagnose(root/"focus",focus)
    old=report(root/"old",896)
    assert all(old[k]==group for k,group in focus.items())
    report(root/"fresh",192)
    print("Verified 896 archived and 192 new inputs, both placements, four policies and replay traces.")


if __name__=="__main__":
    check(Path(sys.argv[1]))
