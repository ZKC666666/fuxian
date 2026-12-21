"""按输入配对，独立复核基准任务链、信息边界和异常轨迹。"""
from collections import defaultdict
from pathlib import Path
import sys

from check_impact import audit, backtrace, groups
from evaluate_priority import read, save, key
from check_inheritance import timing, compare
from check_impact import read as numeric

POLICIES=("base","distance","stage","fixed","prior","known","chain")
ONLINE=POLICIES[:5]


def verify_chains(folder):
    archive=Path("decision_results")
    raw=list(read(folder/"inputs.csv"))
    assert raw==list(read(archive/"inputs.csv")) and len(raw)==128
    cases={key(r):int(r["n"]) for r in raw}
    links=defaultdict(dict)
    for r in read(folder/"chains.csv"):
        d=int(r["base_drop"])
        assert d not in links[key(r)]
        links[key(r)][d]=r
    assert links.keys()==cases.keys()
    expected={}
    for run,(i,ops),(j,routes) in zip(numeric(archive/"runs.csv"),groups(archive/"operations.csv","op"),
                                      groups(archive/"routes.csv","drop")):
        assert i==j==run["run"]
        c=key(run)
        if c in expected:
            continue
        expected[c]=run["finish"]
        incoming=audit(run,ops,routes)
        _,_,critical=backtrace(run,ops,routes,incoming)
        assert links[c].keys()==routes.keys()
        for d,r in links[c].items():
            parent=ops[routes[d]["producer"]]
            assert r["block"]==parent["block"] and r["producer"]==parent["name"]
            assert int(r["critical"])==int(d in critical)
    assert len(cases)==len(expected)==128
    return cases,expected


def load(folder,cases,expected):
    stats,times,first,seen={},defaultdict(list),{},set()
    results=defaultdict(dict)
    old={key(r):r for r in read(Path("ablation_results/decisions.csv")) if r["method"]=="hybrid"}
    for r in read(folder/"runs.csv"):
        c,m,rep=key(r),r["method"],int(r["round"])
        assert c in cases and m in POLICIES and 1<=rep<=7 and (c,m,rep) not in seen
        seen.add((c,m,rep))
        f=int(r["finish"])
        assert f==-1 or 1<=f<=500
        row={x:int(r[x]) for x in ("finish","calls","changed","edges","searches")}
        order=tuple(map(int,r["first"].split()))
        assert len(order)==len(set(order))==2*cases[c]
        row["first"]=order
        assert stats.setdefault((c,m),row)==row
        if m in ONLINE:
            assert first.setdefault((c[0],m),order)==order
        if m=="base":
            assert expected[c]==f and row["changed"]==0
            assert all(row[k]==int(old[c][k]) for k in ("edges","searches"))
        values=list(map(int,r["ns"].split()))
        assert 0<=row["changed"]<=row["calls"]<=len(values)<=(500 if f<0 else f)
        assert min(values)>=0
        times[c,m].extend(values)
        results[c][m]=f
    assert len(seen)==len(cases)*7*7
    return results,stats,times


def summarize(folder,cases,results,stats,times):
    summaries,choices,contrasts,outcomes=[],[],[],[]
    for c,n in cases.items():
        values=results[c]
        best=lambda methods:min((values[m] for m in methods if values[m]>0))
        outcomes.append(dict(layout=c[0],variant=c[1],n=n,**{m:values[m] for m in POLICIES},
                             best_online=best(ONLINE),best_any=best(POLICIES)))
    batches={"all":list(cases),"old":list(cases)[:64],"new":list(cases)[64:]}
    batches.update({str(n):[c for c in cases if cases[c]==n] for n in (9,12,15,25)})
    for name,keys in batches.items():
        common=[c for c in keys if min(results[c].values())>0]
        for m in POLICIES:
            done=[c for c in keys if results[c][m]>0]
            summaries.append(dict(sample=name,method=m,inputs=len(keys),done=len(done),
                completed_steps=sum(results[c][m] for c in done),common=len(common),
                common_steps=sum(results[c][m] for c in common),
                reranked=sum(stats[c,m]["changed"] for c in common),
                edges=sum(stats[c,m]["edges"] for c in common),
                **timing(t for c in common for t in times[c,m])))
            if m!="base":
                delta=compare([results[c] for c in keys],"base",m)
                total=sum(results[c]["base"] for c in done)
                contrasts.append(dict(sample=name,method=m,**delta,paired_base=total,
                                      saved_pct=round(100*delta["saved"]/total,3)))
        for scope,methods in (("online",ONLINE),("all",POLICIES)):
            base=sum(results[c]["base"] for c in keys)
            gains=[results[c]["base"]-min(results[c][m] for m in methods if results[c][m]>0) for c in keys]
            choices.append(dict(sample=name,scope=scope,inputs=len(keys),improved=sum(g>0 for g in gains),
                                base=base,best=base-sum(gains),saved=sum(gains),
                                saved_pct=round(100*sum(gains)/base,3)))
    save(folder/"summary.csv",summaries)
    save(folder/"comparison.csv",contrasts)
    save(folder/"outcomes.csv",outcomes)
    save(folder/"selection.csv",choices)


def diagnose(folder,stats):
    audit_dir=folder/"audit"
    for m in ("prior","known"):
        s=stats[("new25_7","draw1"),m]
        grants=list(numeric(audit_dir/(m+"_transfers.csv")))
        assert len(grants)==s["edges"] and len(list(read(audit_dir/(m+"_searches.csv"))))==s["searches"]
        if m=="known":
            arrivals=[(r["step"],r["id"]) for r in numeric(audit_dir/"known_states.csv")
                      if r["id"] in (3,4) and (r["next_x"],r["next_y"])==(r["gx"],r["gy"])]
            assert arrivals==[(39,4),(60,3)] and s["finish"]==150
            continue
        orders={(r["step"],r["id"]):r for r in numeric(audit_dir/"prior_order.csv")}
        positions={(r["step"],r["id"]):r for r in numeric(audit_dir/"prior_states.csv")}
        transfers=[r["step"] for r in grants if r["requester"]==3 and r["receiver"]==4]
        assert max(t for t,d in positions)==500 and s["finish"]==-1
        rows=[]
        for t in range(transfers[0],501):
            def cell(d,pre=""):
                p=positions[t,d]
                return str(p[pre+"x"])+"/"+str(p[pre+"y"])
            rows.append(dict(step=t,p3=cell(3),p4=cell(4),next3=cell(3,"next_"),next4=cell(4,"next_"),
                             rank3=orders[t,3]["rank"],rank4=orders[t,4]["rank"],
                             score3=orders[t,3]["score_1e10"]/1e10,score4=orders[t,4]["score_1e10"]/1e10,
                             grant=int(t in transfers)))
        # Regression check of the observed timeout, never used for ordering.
        assert transfers==list(range(43,500,4))
        for k,r in enumerate(rows):
            assert r["p3"]==r["next3"]=="29/52"
            assert r["p4"]==("27/52" if k%4==0 else "27/53")
            assert r["next4"]==("27/52" if k%4==3 else "27/53")
            assert (r["rank3"]<r["rank4"])==(k%4==0)
        save(folder/"cycle.csv",rows)
        print("3 to 4 grants",len(transfers),"first/last",transfers[0],transfers[-1],
              "gaps",sorted(set(b-a for a,b in zip(transfers,transfers[1:]))))


def main(folder):
    cases,expected=verify_chains(folder)
    results,stats,times=load(folder,cases,expected)
    summarize(folder,cases,results,stats,times)
    diagnose(folder,stats)
    print("Verified 128 inputs, 7 policies, 7 measured rounds and offline chain membership.")


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("Run with assertions enabled")
    main(Path(sys.argv[1]))
