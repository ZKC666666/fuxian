"""复核单次撤销回放。所有差值均为原轨迹减去撤销后的轨迹，正数表示撤销后更快。"""
from collections import Counter, defaultdict
from pathlib import Path
import sys

from check_impact import audit, backtrace, groups, read, write
from evaluate_priority import key

ARCHIVE = Path("ablation_results")


def verify_runs(folder):
    inputs = list(read(folder/"inputs.csv"))
    assert inputs==list(read(ARCHIVE/"inputs.csv")) and len(inputs)==128
    archived = {key(r):r for r in read(ARCHIVE/"outcomes.csv")}
    runs = {r["run"]:r for r in read(folder/"runs.csv")}
    trials = list(read(folder/"choices.csv"))
    alt = {r["alternative"]:r for r in trials if r["executed"]}
    assert len(alt)==sum(r["executed"] for r in trials)
    assert set(runs)==set(range(1,len(runs)+1)) and alt.keys()<=runs.keys()
    bases = sorted(runs.keys()-alt.keys())
    assert [key(runs[n]) for n in bases]==list(map(key,inputs))
    for n in bases:
        assert runs[n]["finish"]==archived[key(runs[n])]["hybrid"]
        runs[n]["sample"]=archived[key(runs[n])]["sample"]
    for n,r in runs.items():
        assert r["method"]=="hybrid" and not r["handoff"] and not r["withheld"]
        assert 1<=r["finish"]<=500 or r["finish"]==-1
        if n in alt:
            ref=runs[alt[n]["base"]]
            assert key(r)==key(ref) and r["outcomes"]==ref["outcomes"]
    return runs,bases,trials,alt


def verify_choices(runs,bases,trials):
    counts = Counter()
    grants = defaultdict(list)
    for event in read(ARCHIVE/"events.csv"):
        if event["variant"]!="bay":
            grants[key(event),event["step"],event["root"]].append(event)
    third = {key(r):r for r in read(ARCHIVE/"decisions.csv") if r["method"]=="hybrid"}
    unique = set()
    for r in trials:
        n,t,i,k = r["base"],r["step"],r["actor"],r["kind"]
        assert n in bases and r["hits"]==r["executed"]==int(r["alternative"]>0)
        assert (n,t,i,k) not in unique
        unique.add((n,t,i,k))
        members = {int(j) for j in str(r["participants"]).split()}
        assert i in members
        if k=="yield":
            group=grants.pop((key(runs[n]),t,i))
            assert members=={i}|{e["receiver"] for e in group}
            assert r["executed"]==any(e["actual"]==e["proposed"] and
                                      e["actual"] not in (e["baseline"],e["from"]) for e in group)
        else:
            assert k in ("early","fallback") and members=={i}
        counts[n,k]+=1
    assert not grants
    for n in bases:
        ref=third[key(runs[n])]
        assert counts[n,"early"]==ref["immediate"] and counts[n,"fallback"]==ref["fallback"]


def point(v):
    return tuple(map(int,v.split("/")))


def verify_witnesses(folder,alt):
    seen = {}
    for r in read(folder/"blocking.csv"):
        n,d = r["alternative"],r["other"]
        event = alt[n]
        assert (n,d) not in seen and r["step"]>=event["step"]
        assert r["actor"] in map(int,str(event["participants"]).split())
        p,q = point(r["from"]),point(r["target"])
        assert sum(abs(x-y) for x,y in zip(p,q))==1
        assert any(max(abs(x-y) for x,y in zip(q,point(r[f])))<2
                   for f in ("previous","current","planned"))
        seen[n,d] = r["step"]
    return seen


def describe(folder,runs,bases,alt):
    live = defaultdict(set)
    for r in read(folder/"live.csv"):
        live[r["base"],r["step"]].add(r["id"])
    witness = verify_witnesses(folder,alt)
    effects,affected,participants = [],[],[]
    op_groups,route_groups = groups(folder/"operations.csv","op"),groups(folder/"routes.csv","drop")
    for n in runs:
        o,ops=next(op_groups)
        j,routes=next(route_groups)
        assert n==o==j
        incoming=audit(runs[n],ops,routes)
        if n in bases:
            base=n
            ref=runs[n]
            original=routes
            _,visited,chain=backtrace(ref,ops,routes,incoming)
            continue
        event=alt[n]
        assert event["base"]==base
        t=event["step"]
        members=set(map(int,str(event["participants"]).split()))
        active=live[base,t]
        assert members<=active
        extra = []
        direct = 0
        for d in sorted(active):
            a,b = original[d],routes[d]
            assert all(a[f]==b[f] for f in ("issued","producer","op","x","y"))
            assert a["issued"]<=t<=a["arrived"] and (not b["arrived"] or b["arrived"]>=t)
            if d in members:
                assert b["arrived"] or runs[n]["finish"]<0
                if b["arrived"]:
                    role = "receiver" if d!=event["actor"] else "actor"
                    participants.append(dict(alternative=n,role=role,id=d,on_chain=int(d in chain),
                        moved_delta=a["moved"]-b["moved"],wait_delta=a["idle"]-b["idle"],
                        arrival_delta=a["arrived"]-b["arrived"]))
                continue
            step=witness.pop((n,d),0)
            direct+=bool(step)
            if not b["arrived"]:
                assert runs[n]["finish"]<0
                continue
            wait=a["idle"]-b["idle"]
            delay=a["arrived"]-b["arrived"]
            if wait<=0:
                continue
            item=dict(alternative=n,other=d,extra_wait=wait,arrival_delay=delay,
                      on_chain=int(d in chain),feeds_chain=int(a["op"] in visited),witness_step=step)
            extra.append(item)
            affected.append(item)
        end=runs[n]["finish"]
        delta=ref["finish"]-end if end>0 else None
        def any_extra(field):
            return int(any(e[field] for e in extra))
        effects.append(dict(sample=ref["sample"],layout=ref["layout"],variant=ref["variant"],
            **event,others=len(active-members),extra=len(extra),direct=direct,
            direct_extra=any_extra("witness_step"),on_chain=any_extra("on_chain"),
            feeds_chain=any_extra("feeds_chain"),late=int(any(e["arrival_delay"]>0 for e in extra)),
            chain_late=int(any(e["arrival_delay"]>0 and e["on_chain"] for e in extra)),
            finish=ref["finish"],replay=end,saved=delta))
    assert not witness and next(op_groups,None) is None and next(route_groups,None) is None
    write(folder/"effects.csv",effects)
    write(folder/"affected.csv",affected)
    write(folder/"participants.csv",participants)
    return effects


def summarize(folder,runs,bases,trials,effects):
    totals,best = [],[]
    for sample in ("old","new","all"):
        ids = [n for n in bases if sample=="all" or runs[n]["sample"]==sample]
        for k,kinds in (("early",{"early"}),("fallback",{"fallback"}),("bfs",{"early","fallback"}),
                        ("yield",{"yield"}),("all",{"early","fallback","yield"})):
            subset=[e for e in effects if e["kind"] in kinds and e["base"] in ids]
            attempted=sum(e["kind"] in kinds and e["base"] in ids for e in trials)
            deltas=[e["saved"] for e in subset if e["saved"] is not None]
            gains=[e for e in subset if (e["saved"] or 0)>0]
            fields=("changed","direct","extra","direct_extra","late","on_chain","feeds_chain","chain_late")
            totals.append(dict(sample=sample,kind=k,attempts=attempted,executed=len(subset),
                **{f:sum(bool(e[f]) for e in subset) for f in fields},
                faster=len(gains),tied=deltas.count(0),slower=sum(d<0 for d in deltas),
                timeout=len(subset)-len(deltas),faster_extra=sum(bool(e["extra"]) for e in gains),
                faster_chain=sum(e["on_chain"] for e in gains),peak=max([e["saved"] for e in gains]+[0]),
                max_loss=-min(deltas+[0]),gain_inputs=len({e["base"] for e in gains})))
    for n in bases:
        ref = runs[n]
        gains = [e for e in effects if e["base"]==n and (e["saved"] or 0)>0]
        win = max(gains,key=lambda e:e["saved"],default={})
        best.append(dict(base=n,sample=ref["sample"],layout=ref["layout"],variant=ref["variant"],
                         finish=ref["finish"],alternative=win.get("alternative",0),
                         kind=win.get("kind","keep"),saved=win.get("saved",0)))
    write(folder/"totals.csv",totals)
    write(folder/"best_single.csv",best)
    print("Baseline steps",sum(b["finish"] for b in best),"hindsight savings",sum(b["saved"] for b in best))


def diagnose(folder,effects):
    rows = []
    participants=defaultdict(list)
    for r in read(folder/"participants.csv"):
        assert r["moved_delta"]+r["wait_delta"]==r["arrival_delta"]
        participants[r["alternative"]].append(r)
    for kind in ("bfs","yield","all"):
        group=[e for e in effects if kind=="all" or (e["kind"]=="yield")==(kind=="yield")]
        for tag in ("extra","direct_extra","on_chain","chain_late","extra_off_chain","no_extra"):
            if tag=="extra_off_chain":
                subset=[e for e in group if e["extra"] and not e["on_chain"]]
            elif tag=="no_extra":
                subset=[e for e in group if not e["extra"]]
            else:
                subset=[e for e in group if e[tag]]
            gains=[e for e in subset if (e["saved"] or 0)>0]
            def late(role,more_moves=False):
                return sum(any(p["role"]==role and p["arrival_delta"]>0 and
                               (not more_moves or p["moved_delta"]>0)
                               for p in participants[e["alternative"]]) for e in gains)
            rows.append(dict(kind=kind,condition=tag,events=len(subset),faster=len(gains),
                             tied=sum(e["saved"]==0 for e in subset),
                             slower=sum((e["saved"] or 0)<0 for e in subset),
                             gain_actor_late=late("actor"),gain_actor_late_longer=late("actor",True),
                             gain_receiver_late=late("receiver"),
                             gain_inputs=len({e["base"] for e in gains})))
    write(folder/"diagnosis.csv",rows)


def opportunity(folder,runs,bases,effects):
    """每份允许保留原决策或只改一次。各筛选条件单独计算，不能跨行求和。"""
    rows = []
    for sample in ("old","new","all"):
        ids = {n for n in bases if sample=="all" or runs[n]["sample"]==sample}
        total = sum(runs[n]["finish"] for n in ids)
        events = [e for e in effects if e["base"] in ids]
        filters = dict(all=events,bfs=[e for e in events if e["kind"]!="yield"],
                       transfer=[e for e in events if e["kind"]=="yield"],
                       extra_off_chain=[e for e in events if e["extra"] and not e["on_chain"]])
        for field in ("extra","direct_extra","on_chain"):
            filters[field] = [e for e in events if e[field]]
        for label,subset in filters.items():
            best = Counter()
            for e in subset:
                if (e["saved"] or 0)>best[e["base"]]:
                    best[e["base"]]=e["saved"]
            saved=sum(best.values())
            rows.append(dict(sample=sample,condition=label,events=len(subset),
                faster=sum((e["saved"] or 0)>0 for e in subset),gain_inputs=len(best),
                gain_layouts=len({runs[n]["layout"] for n in best}),steps=total,
                best_saved=saved,pct=round(100*saved/total,3)))
    write(folder/"opportunity.csv",rows)


def main(folder):
    runs,bases,trials,alt = verify_runs(folder)
    verify_choices(runs,bases,trials)
    effects = describe(folder,runs,bases,alt)
    summarize(folder,runs,bases,trials,effects)
    diagnose(folder,effects)
    opportunity(folder,runs,bases,effects)
    print(f"Verified {len(bases)} base runs and {len(effects)} single-decision replays.")


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions for validation")
    main(Path(sys.argv[1]))
