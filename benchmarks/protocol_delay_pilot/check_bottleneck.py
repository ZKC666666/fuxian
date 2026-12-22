"""对 D 组做完整流程时间核算。所有缩短时间的计算都是离线放松，不能执行。"""
from collections import defaultdict
from itertools import groupby
from wait_chains import THRESHOLDS, record_waits
from pathlib import Path
import sys

from check_impact import audit, groups, read, write
from site_audit import audit_sites, parse_positions

ROOT=Path(__file__).resolve().parents[2]
WAITS=("ordered_wait","queue","current","history","planned","other")
PARTS=("direct","extra","idle","dispatch","place","activation","duration","output_wait")
TERMINAL=("output","waste")


def dependencies(o,rows):
    return set(int(x) for x in o["gates"].split()) | {r["producer"] for r in rows}


def prepare(run,ops,routes,incoming):
    for i,o in ops.items():
        rows=[routes[d] for d in incoming[i]]
        o["routes"]=rows
        o["parents"]=dependencies(o,rows)
        o["place"]=o["placed"]-o["ready"]
        o["activation"]=o["start"]-o["arrived"]
        o["span"]=o["arrived"]-o["placed"]+1
        o["lag"]=o["place"]+o["activation"]+o["output_wait"]
        assert o["span"]==max([1]+[r["moved"]+r["idle"] for r in rows])
        assert all(ops[p]["finish"]<o["ready"] for p in o["parents"])
    assert max(o["finish"] for o in ops.values())==run["finish"]


def trace(run,ops):
    # 每层只回溯一条实际最晚完成的前置链，并列按编号。
    remaining=run["finish"]
    candidates=ops.keys()
    while candidates:
        i=min(candidates,key=lambda j:(-ops[j]["finish"],j))
        o=ops[i]
        assert o["finish"]==remaining
        r=min(o["routes"],key=lambda x:(-x["arrived"],x["drop"]),default={})
        fields={k:r.get(k,0) for k in ("direct","extra","idle",*WAITS)}
        fields["dispatch"]=int(not r or not (r["moved"]+r["idle"]))
        fields.update({k:o[k] for k in ("place","activation","duration","output_wait")})
        remaining-=sum(fields[k] for k in PARTS)
        assert remaining==o["ready"]-1
        yield dict(run=run["run"],op=i,type=o["type"],drop=r.get("drop",0),
                   first=o["ready"],last=o["finish"],**fields)
        candidates=o["parents"]
    assert remaining==0


def port_floor(releases):
    # 一个固定输出口。所有占用时长相同，最早释放者先走给出最早末次到达。
    last=-3
    for t in sorted(releases):
        last=max(last+3,t)
    return last


def completion(order,mode):
    finish={}
    arrivals=defaultdict(list)
    for i,o in order:
        parent=max((finish[p] for p in o["parents"]),default=0)
        lag=0 if mode=="relaxed" else o["lag"]
        terminal=o["type"] in TERMINAL
        elapsed=1
        for r in o["routes"]:
            ticks=r["moved"]+r["idle"]
            if mode=="no_idle":
                ticks=r["moved"]
            elif mode=="no_extra":
                ticks-=r["extra"]
            elif mode=="no_queue":
                ticks-=r["queue"]
            elif mode.startswith(("chain","current")):
                ticks-=r.get(mode,0)
            elif (mode in ("direct","capacity","relaxed") or
                  (mode=="last_leg" and terminal) or (mode=="internal" and not terminal)):
                ticks=r["direct"]
            elapsed=max(elapsed,ticks)
        finish[i]=parent+lag+elapsed+o["duration"]
        if mode=="actual":
            assert finish[i]==o["finish"]
        if terminal:
            assert o["duration"]==1
            arrivals[o["type"]].append(finish[i]-1)
    value=max(finish.values())
    if mode in ("capacity","relaxed"):
        # 仅对末端无后继的并行流程施加共享口约束，复检的废液口暂放松。
        if "output" in arrivals or not any(o["gates"] for _,o in order):
            value=max([value]+[port_floor(t)+1 for t in arrivals.values()])
    return value


def sensitivity(run,ops):
    order=sorted(ops.items(),key=lambda x:x[1]["finish"])
    for kind in TERMINAL:
        times=sorted(o["arrived"] for o in ops.values() if o["type"]==kind)
        assert all(b-a>=3 for a,b in zip(times,times[1:]))
    modes=("actual","no_idle","no_extra","no_queue","last_leg","internal","direct","capacity","relaxed")
    modes+=tuple(kind+str(t) for kind in ("chain","current") for t in THRESHOLDS)
    results={m:completion(order,m) for m in modes}
    assert results["actual"]==run["finish"]
    assert results["direct"]<=results["capacity"]<=results["actual"]
    assert results["relaxed"]<=results["capacity"]
    return {m+"_gain":run["finish"]-results[m] for m in modes[1:]}


def verify_run(run,stats,ref,sample,routes):
    assert run["run"]==stats["run"] and run["finish"]==ref["finish"]
    assert run["finish"]>0 and run["outcomes"]==sample["outcomes"]
    assert (run["layout"],run["variant"],sample["level"])==(ref["layout"],ref["variant"],ref["level"])
    for k in ("commands","waits","early_commands","early_wait","edges"):
        assert stats[k]==ref[k]
    assert stats["waits"]==sum(r["idle"] for r in routes.values())
    assert stats["commands"]==sum(r["moved"]+r["idle"] for r in routes.values())


def analyze(folder):
    inputs=list(read(folder/"inputs.csv"))
    assert inputs==list(read(ROOT/"control_results/inputs.csv"))
    old=[r for r in read(ROOT/"control_results/runs.csv") if r["method"]=="D"]
    streams=(read(folder/"runs.csv"),read(folder/"counts.csv"),old,inputs,
             groups(folder/"operations.csv","op"),groups(folder/"routes.csv","drop"),
             groups(folder/"positions.csv","step"))
    waits={i:list(rows) for i,rows in groupby(read(folder/"waits.csv"),key=lambda r:r["run"])}
    chains,sites,metrics,episodes=[],[],[],[]
    for run,stats,ref,sample,(a,ops),(b,routes),(c,frames) in zip(*streams,strict=True):
        assert a==b==c==run["run"]==len(metrics)+1
        verify_run(run,stats,ref,sample,routes)
        incoming=audit(run,ops,routes)
        events={(e["step"],e["drop"]):e for e in waits.pop(a,[])}
        assert len(events)==stats["waits"]
        episodes.extend(record_waits(a,events,routes,WAITS))
        positions={t:parse_positions(row) for t,row in frames.items()}
        choices=list(audit_sites(run,ops,routes,incoming,positions))
        prepare(run,ops,routes,incoming)
        chain=list(trace(run,ops))
        critical={e["op"] for e in chain}
        for site in choices:
            site["on_chain"]=int(site["op"] in critical)
        chains.extend(chain)
        sites.extend(choices)
        row=dict(run=a,layout=run["layout"],variant=run["variant"],level=sample["level"],n=run["n"],
                 finish=run["finish"],last_type=chain[0]["type"])
        row.update({k:sum(e[k] for e in chain) for k in (*PARTS,*WAITS)})
        row["terminal_steps"]=sum(e["direct"]+e["extra"]+e["idle"] for e in chain if e["type"] in TERMINAL)
        row["terminal_direct"]=sum(e["direct"] for e in chain if e["type"] in TERMINAL)
        row.update(sensitivity(run,ops))
        if run["n"]!=12:
            mixes=[s for s in choices if s["type"]=="mix"]
            # Dispense 交接与时长 2，Mix 3，Detect 交接与时长 3，终端时长 1。
            assert row["finish"]-row["direct_gain"]==9+max(s["leg"] for s in mixes)
            for key in ("best_grid","triangle"):
                row[key+"_gap"]=max(s["leg"] for s in mixes)-max(s[key] for s in mixes)
        else:
            row["best_grid_gap"]=row["triangle_gap"]=0
        for kind in ("chain","current"):
            for length in THRESHOLDS:
                k=kind+str(length)
                row[k]=sum(r.get(k,0) for r in routes.values())
                assert 0<=row[k+"_gain"]<=row["no_idle_gain"]
        row.update(stats)
        row["all_direct"]=sum(r["direct"] for r in routes.values())
        row["all_extra"]=sum(r["extra"] for r in routes.values())
        row["all_early"]=sum(o["arrived"]-r["arrived"] for o in ops.values() for r in o["routes"])
        row["all_module_wait"]=sum(o["place"] for o in ops.values() if o["module"])
        row["all_activation"]=sum(o["activation"] for o in ops.values())
        row["all_held"]=sum(o["held"] for o in ops.values())
        for k in WAITS:
            row["all_"+k]=sum(r[k] for r in routes.values())
        assert row["all_direct"]+row["all_extra"]+row["waits"]==row["commands"]
        metrics.append(row)
    assert len(metrics)==512 and not waits
    write(folder/"episodes.csv",episodes)
    write(folder/"chain.csv",chains)
    write(folder/"sites.csv",sites)
    write(folder/"metrics.csv",metrics)
    return metrics,sites


def report(folder,metrics,sites):
    by_group={"all":metrics}
    for label in ("old","new","parallel","review"):
        by_group[label]=[r for r in metrics if {
            "old":r["level"]=="old", "new":r["level"]!="old",
            "parallel":r["n"]!=12, "review":r["n"]==12}[label]]
    for n in (9,12,15,25):
        by_group[f"n{n}"]=[r for r in metrics if r["n"]==n]
    for level in range(3):
        by_group[f"pair{level}"]=[r for r in metrics if r["level"]==level]
    totals,tests,placement=[],[],[]
    for name,rows in by_group.items():
        total=sum(r["finish"] for r in rows)
        nums={k:sum(r[k] for r in rows) for k in rows[0]
              if k not in ("run","level","n") and isinstance(rows[0][k],int)}
        totals.append(dict(group=name,inputs=len(rows),**nums))
        for key,value in nums.items():
            if not key.endswith("_gain"):
                continue
            tests.append(dict(group=name,test=key,positive=sum(r[key]>0 for r in rows),
                              saved=value,percent=round(value*100/total,4)))
        selected={r["run"] for r in rows}
        two=[s for s in sites if s["inputs"]==2 and s["run"] in selected]
        changes=[s for s in two if s["tail_change"]!="" and s["fixed_gain"]>0]
        placement.append(dict(group=name,two=len(two),fixed=sum(s["fixed_gain"]>0 for s in two),
                              swap=sum(s["swap_gain"]>0 for s in two),
                              flex=sum(s["flex_gain"]>0 for s in two),parallel_changes=len(changes),
                              shorter=sum(s["fixed_gain"]>s["tail_change"] for s in changes),
                              equal=sum(s["fixed_gain"]==s["tail_change"] for s in changes),
                              longer=sum(s["fixed_gain"]<s["tail_change"] for s in changes)))
    write(folder/"summary.csv",totals)
    write(folder/"sensitivity.csv",tests)
    write(folder/"placement.csv",placement)


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("请开启断言")
    folder=Path(sys.argv[1])
    report(folder,*analyze(folder))
