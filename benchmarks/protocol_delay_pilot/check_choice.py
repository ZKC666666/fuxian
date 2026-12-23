"""按物理布局聚类，分别核对在线完整运行和同一历史下的单次改选。"""
from collections import defaultdict
from math import ceil
from pathlib import Path
import sys

from audit_stalls import points, suffix
from check_impact import read, write
from check_site_replay import key
from freeze_inputs import freeze
from summarize_preview import interval, mean_us, over


def token(row):
    return (*key(row),row["site"])


def parse_options(e):
    options=[tuple(map(int,part.split("/"))) for part in e["options"].split()]
    local=set(map(int,e["local"].split()))
    assert set(map(int,e["core"].split())) <= local
    assert len(options)==len({p[0] for p in options})
    assert all(i in local and length>0 and 0<=extra<=length and radius>=0
               for i,length,extra,radius in options)
    for m,index in (("N",1),("M",3),("E",2)):
        best=min(options,key=lambda p:(p[index],p[1],p[0]))[0] if options else 0
        assert e[m]==best
    return {o[0] for o in options}


def load(folder):
    inputs={key(r):r for r in read(folder/"inputs.csv")}
    rows=list(read(folder/"runs.csv"))
    runs={token(r):r for r in rows}
    assert runs.keys()=={(*k,m) for k in inputs for m in "BC"} and len(rows)==2*len(inputs)
    waves={}
    for k,r in runs.items():
        r["size"]=inputs[k[:3]]["n"]
        assert waves.setdefault((k[0],k[2],k[3]),r["wave"])==r["wave"]
        assert len(r["wave"].split())==2*r["size"]
        assert all(r[m]==-1 or 0<r[m]<=500 for m in "RNME")
        assert (r["N"]<0)==(r["Y_failure"]!=0)
        for m in "RN":
            ns=list(map(int,r[m.lower()+"_ns"].split()))
            assert len(ns)==(500 if r[m]<0 else r[m]) and min(ns)>=0
            r[m+"_t"]=ns
        if not r["changes"]:
            assert r["N"]==r["R"]
    events=defaultdict(list)
    changes=defaultdict(dict)
    for row in read(folder/"alternates.csv"):
        t=token(row),row["index"]
        assert row["forced"] not in changes[t]
        changes[t][row["forced"]]=row
    tested=set()
    for e in read(folder/"events.csv"):
        k=token(e)
        assert len(events[k])==e["index"]
        assert 1<=e["tick"]<=len(runs[k]["N_t"])
        ids=parse_options(e)
        t=k,e["index"]
        assert e["replayed"]==(bool(ids) and sum(x["N"]>0 for x in events[k])<12)
        if e["replayed"]:
            tested.add(t)
            assert set(changes[t])==(ids-{e["N"]})|{0}
            assert all(x["tick"]==e["tick"] for x in changes[t].values())
        events[k].append(e)
    assert set(changes)==tested
    for k,r in runs.items():
        assert r["tries"]==len(events[k])
        for m in "ME":
            if all(e[m]==e["N"] for e in events[k]):
                assert r[m]==r["N"]
    return runs,events,changes


def single_changes(folder,runs,events,changes):
    per_case=[]
    per_decision=[]
    for k,r in runs.items():
        base=r["N"]
        results=[base]
        skip=[base]
        for e in events[k]:
            if not e["replayed"]:
                continue
            variants=changes[k,e["index"]]
            selected=[(base,e["N"])]+[(x["finish"],i) for i,x in variants.items() if i]
            results.extend(f for f,_ in selected)
            skip.append(variants[0]["finish"])
            best=min(((f,i) for f,i in selected if f>0), default=(-1,0))
            per_decision.append(dict(layout=k[0],variant=k[1],level=k[2],site=k[3],tick=e["tick"],
                selected=e["N"],options=len(selected),base=base,best=best[0],best_id=best[1],
                skip=variants[0]["finish"],worse=any(f<0 or f>base for f,_ in selected[1:]) if base>0 else "",
                gain=max(0,base-best[0]) if base>0 else 0))
        best=min((x for x in results if x>0),default=-1)
        per_case.append(dict(layout=k[0],variant=k[1],level=k[2],site=k[3],R=r["R"],N=base,M=r["M"],E=r["E"],
            alerts=r["tries"],no_route=sum(not e["N"] for e in events[k]),
            multi=sum(len(e["options"].split())>1 for e in events[k]),
            truncated=sum(e["N"]>0 and not e["replayed"] for e in events[k]),
            best=best,skip_best=min((x for x in skip if x>0),default=-1),
            gain=base-best if base>0 else 0))
    write(folder/"by_case.csv",per_case)
    write(folder/"by_choice.csv",per_decision)
    mult=[d for d in per_decision if d["options"]>1]
    good=sum(d["N"] for d in per_case if d["N"]>0)
    gain=sum(d["gain"] for d in per_case)
    return dict(alerts=sum(d["alerts"] for d in per_case),triggered=sum(d["alerts"]>0 for d in per_case),
        empty=sum(d["no_route"] for d in per_case),truncated=sum(d["truncated"] for d in per_case),
        multi=len(mult),multi_cases=sum(d["multi"]>0 for d in per_case),
        better=sum(d["gain"]>0 for d in mult),better_cases=sum(d["gain"]>0 for d in per_case),
        rescued=sum(d["N"]<0<d["best"] for d in per_case),
        rescued_skip=sum(d["N"]<0<d["skip_best"] for d in per_case),
        saved=gain,pct=round(100*gain/good,4))


def failures(folder,runs,events):
    pulses=defaultdict(list)
    ids=defaultdict(list)
    for p in read(folder/"pulses.csv"):
        pulses[token(p)].append(points(p["positions"]))
    for t in read(folder/"unfinished.csv"):
        ids[token(t)].append(t["id"])
    assert pulses.keys()=={k for k,r in runs.items() if r["N"]<0}
    summary=[]
    for k,seq in pulses.items():
        assert len(seq)==500
        local=ids[k]
        start,period=suffix([tuple(p.get(i) for i in local) for p in seq]) if local else (None,None)
        tail=[e for e in events[k] if start and e["tick"]>start]
        summary.append(dict(layout=k[0],variant=k[1],level=k[2],site=k[3],unfinished=" ".join(map(str,local)),
                            start=start,period=period,tail_attempts=len(tail),
                            tail_has_path=sum(t["N"]>0 for t in tail),
                            tail_complete=sum(t["completed"] for t in tail),
                            R=runs[k]["R"],M=runs[k]["M"],E=runs[k]["E"],Y=runs[k]["Y_failure"]))
    if summary:
        write(folder/"failures.csv",summary)


def breakdown(folder,runs,events,changes):
    """一次只改一处。区分换人、暂不干预、局部计划中断和全流程失败。"""
    groups=defaultdict(list)
    for k,r in runs.items():
        groups["all"].append(k)
        groups["n"+str(r["size"])].append(k)
    rows=[]
    for name,keys in groups.items():
        cases=[k for k in keys if runs[k]["N"]>0]
        total=sum(runs[k]["N"] for k in cases)
        rescued=set()
        choice=skip=extra=both=0
        alerts=stopped=multiple=repeat=better=later=harm=timeout=0
        for k in cases:
            base=runs[k]["N"]
            best=defer=base
            repeat+=len(events[k])>1
            for e in events[k]:
                if not e["replayed"]:
                    continue
                alerts+=1
                stopped+=not e["completed"]
                alternatives=changes[k,e["index"]]
                others=[x["finish"] for i,x in alternatives.items() if i]
                multiple+=bool(others)
                changed=min([base]+[f for f in others if f>0])
                wait=alternatives[0]["finish"]
                better+=changed<base
                later+=0<wait<base
                harm+=wait<0 or wait>base
                timeout+=wait<0
                best=min(best,changed)
                if wait>0:
                    defer=min(defer,wait)
            if best<base:
                rescued.add(k[0])
            choice+=base-best
            skip+=base-defer
            extra+=max(0,defer-best)
            both+=base-min(best,defer)
        rows.append(dict(group=name,done=len(cases),total=total,alerts=alerts,
             not_finished_as_planned=stopped,repeat_cases=repeat,multi=multiple,
             better_choices=better,layouts_better=len(rescued),skip_faster=later,
             skip_worse=harm,skip_timeout=timeout,choice_gain=choice,skip_gain=skip,
             either_gain=both,beyond_skip=extra,choice_pct=round(100*choice/total,4) if total else ""))
    write(folder/"breakdown.csv",rows)


def report(folder):
    runs,events,changes=load(folder)
    choice=single_changes(folder,runs,events,changes)
    failures(folder,runs,events)
    breakdown(folder,runs,events,changes)
    summaries=[]
    paired=[]
    groups=defaultdict(list)
    for k,r in runs.items():
        for name in ("all","n"+str(r["size"]),k[3],"pair_"+str(k[2])):
            groups[name].append(k)
    for label,keys in groups.items():
        for m in "RNME":
            steps=[runs[k][m] for k in keys if runs[k][m]>0]
            ns=sorted(t for k in keys for t in runs[k].get(m+"_t",[]))
            summaries.append(dict(group=label,method=m,cases=len(keys),done=len(steps),steps=sum(steps),
                                  mean_us=mean_us(ns) if ns else "",p99_us=ns[ceil(.99*len(ns))-1]/1000 if ns else "",
                                  over=over(ns) if ns else ""))
        for a,b in ("RN","NM","NE"):
            all_cases=[(k,runs[k][a],runs[k][b]) for k in keys]
            common=[p for p in all_cases if min(p[1:])>0]
            gain=sum(x-y for _,x,y in common)
            lo,hi=interval(common) if label=="all" else ("","")
            paired.append(dict(group=label,ref=a,test=b,common=len(common),saved=gain,
                 pct=round(100*gain/sum(x for _,x,_ in common),4),lo=lo,hi=hi,
                 faster=sum(y<x for _,x,y in common),same=sum(y==x for _,x,y in common),
                 slower=sum(y>x for _,x,y in common),rescued=sum(x<0<y for _,x,y in all_cases),
                 lost=sum(x>0>y for _,x,y in all_cases)))
    write(folder/"summary.csv",summaries)
    write(folder/"paired.csv",paired)
    print(folder.name,choice)
    return dict(group=folder.name,**choice)


if __name__=="__main__":
    root=Path(sys.argv[1])
    freeze(root)
    write(root/"opportunity.csv",[report(root/name) for name in ("normal","stress","dense")
                                  if (root/name/"runs.csv").exists()])
