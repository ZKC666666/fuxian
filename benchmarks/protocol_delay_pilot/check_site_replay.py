"""单次干预。对每个操作只比较从同一历史出发的完整仿真。"""
from collections import defaultdict
from pathlib import Path
from statistics import mean
import sys

from check_impact import read, write
from site_audit import grid, cost

ROOT=Path(__file__).resolve().parents[2]
OLD=ROOT/"bottleneck_results"


def key(r):
    return r["layout"], r["variant"], r["level"]


def cohort(r):
    return "held" if int(r["layout"].split("_")[1])>=32 else "original"


def ports(r):
    return {k:tuple(map(int,v.split("/"))) for k,v in
            (item.split("=") for item in r["ports"].split())}


def audit_inputs(folder):
    inputs=list(read(folder/"inputs.csv"))
    index={key(r):r for r in inputs}
    assert len(index)==len(inputs)==704
    lookup={}
    old=zip(read(OLD/"inputs.csv"),read(OLD/"metrics.csv"),strict=True)
    for r,previous in old:
        k=key(r)
        live=index[k]
        assert all(live[f]==v for f,v in r.items())
        assert live["base"]==previous["finish"]
        assert all(live[f]==previous[f] for f in ("commands","waits"))
        lookup[previous["run"]]=k
    assert len(lookup)==512
    layouts=defaultdict(set)
    draws=defaultdict(set)
    for r in inputs:
        occupied=frozenset(ports(r).values())
        assert len(occupied)==2*r["n"]
        layouts[r["layout"]].add(occupied)
        draws[r["layout"],r["variant"]].add(r["outcomes"])
    assert all(len(v)==1 for v in layouts.values())
    assert len(layouts)==len({next(iter(s)) for s in layouts.values()})==160
    assert all(len(v)==1 for v in draws.values())
    for name in layouts:
        assert draws[name,"draw0"]!=draws[name,"draw1"]
    assert sum(r["base"]<=0 for r in inputs)==0, "report unfinished baselines separately"
    return index,lookup


def check_archive(lookup):
    ops={(r["run"],r["op"]):r for r in read(OLD/"operations.csv")}
    return {(lookup[s["run"]],s["op"]):(s,ops[s["run"],s["op"]])
            for s in read(OLD/"sites.csv") if s["inputs"]==2}


def verify_first(sample,decisions):
    # 第三步只存在入口液滴，独立重建合法集合、原工位和三个备选。
    review=sample["n"]==12
    n=sample["n"]
    assert len(decisions)==n
    boundary=ports(sample)
    free=grid(30 if n<=12 else 60).copy()
    for i,rows in enumerate(decisions):
        assert rows[0]["task"]==("check_" if review else "mix_")+str(i)
        positions=[boundary[f"dispense_{leg}_{i}" if review else f"source_{i}_{leg}"] for leg in "ab"]
        a,b=positions
        def score(k):
            x,y=free[k]
            squared=(2*x-a[0]-b[0])**2+(2*y-a[1]-b[1])**2
            return cost((x,y),positions),squared,k
        original=min(free,key=lambda k:score(k)[1:])
        choices=[original]+sorted((k for k in free if k!=original),key=score)[:3]
        assert [r["module"] for r in rows]==choices
        for r in rows:
            assert r["eligible"]==len(free) and score(r["module"])==(r["slow"],r["center2"],r["module"])
        del free[original]


def decision(rows,sample):
    ref=rows[0]
    assert [r["rank"] for r in rows]==list(range(min(4,ref["eligible"])))
    assert len(set(r["module"] for r in rows))==len(rows)
    assert ref["finish"]==sample["base"] and ref["commands"]==sample["commands"]
    assert ref["all_wait"]==sample["waits"]
    for r in rows:
        assert all(r[k]==ref[k] for k in ("task","wave","tick","eligible","peer_count"))
        assert r["finish"]==-1 or r["tick"]<=r["arrived"]<=r["finish"]<=500
        assert 0<=r["late_peers"]<=r["peer_count"]
    success=[r for r in rows if r["finish"]>0]
    best=min(success,key=lambda r:(r["finish"],r["rank"]))
    simple=min(rows,key=lambda r:(r["slow"],r["center2"],r["module"]))
    faster=[r for r in success if r["finish"]<ref["finish"]]
    local=[r for r in success if r["arrived"]<ref["arrived"]]
    fields=("layout","level","variant","op","task","tick","wave")
    return dict(**{k:ref[k] for k in fields},cohort=cohort(ref),n=sample["n"],
                base=ref["finish"],original=ref["module"],chosen=best["module"],
                best=best["finish"],gain=ref["finish"]-best["finish"],
                simple=simple["finish"],simple_module=simple["module"],
                chosen_arrival_delta=best["arrived"]-ref["arrived"],
                chosen_peer_wait_delta=best["peer_wait"]-ref["peer_wait"],
                chosen_peer_arrival_delta=best["peer_arrival"]-ref["peer_arrival"],
                alternatives=len(rows)-1,faster=len(faster),equal=sum(r["finish"]==ref["finish"] for r in success)-1,
                slower=sum(r["finish"]>ref["finish"] for r in success),timeout=len(rows)-len(success),
                local_faster=len(local),local_backfire=sum(r["finish"]>ref["finish"] for r in local),
                late_but_wins=sum(r["arrived"]>ref["arrived"] for r in faster),
                peers_later=sum(r["late_peers"]>0 for r in success),
                peers_wait_more=sum(r["peer_wait"]>ref["peer_wait"] for r in success))


def audit(folder):
    samples,lookup=audit_inputs(folder)
    archive=check_archive(lookup)
    groups=defaultdict(list)
    for r in read(folder/"options.csv"):
        groups[key(r),r["op"]].append(r)
    first=defaultdict(list)
    results=[]
    for (k,op),rows in groups.items():
        base=rows[0]
        if cohort(base)=="original":
            s,expected=archive.pop((k,op))
            assert base["eligible"]==s["available"] and base["slow"]==s["chosen"]
            assert min(r["slow"] for r in rows)==s["fixed"]
            assert base["module"]==expected["module"] and base["arrived"]==expected["arrived"]
        if base["wave"]=="first":
            first[k].append(rows)
        results.append(decision(rows,samples[k]))
    assert not archive and samples.keys()==first.keys()
    for k,rows in first.items():
        verify_first(samples[k],rows)
    write(folder/"decisions.csv",results)
    return results


def per_input(rows):
    first=rows[0]
    best=max(rows,key=lambda r:r["gain"])
    changes=[r for r in rows if r["simple_module"]!=r["original"]]
    return {**{k:first[k] for k in ("layout","variant","level","cohort","n","base")},
            "decisions":len(rows),"improved":sum(r["gain"]>0 for r in rows),
            "avg_gain":mean(r["gain"] for r in rows),"max_gain":best["gain"],
            "max_op":best["op"],"max_module":best["chosen"],
            "simple_changed":len(changes),
            "simple_timeout":sum(r["simple"]<0 for r in rows),
            "simple_gain":mean(r["base"]-r["simple"] for r in rows) if
                          all(r["simple"]>0 for r in rows) else ""}


def summarize(name,rows):
    inputs=defaultdict(list)
    for r in rows:
        inputs[key(r)].append(r)
    samples=[per_input(group) for group in inputs.values()]
    total=sum(r["base"] for r in samples)
    simple=[r for r in samples if r["simple_gain"]!=""]
    pct=lambda field:round(sum(r[field] for r in samples)*100/total,4)
    result=dict(group=name,layouts=len({r["layout"] for r in rows}),inputs=len(samples),
                total=total,decisions=len(rows),improved=sum(r["gain"]>0 for r in rows),
                possible=sum(r["max_gain"]>0 for r in samples),
                avg_steps=round(mean(r["avg_gain"] for r in samples),4),
                avg_pct=pct("avg_gain"),max_steps=sum(r["max_gain"] for r in samples),
                max_pct=pct("max_gain"),
                simple_changes=sum(r["simple_changed"] for r in samples),
                simple_timeout=sum(r["simple_timeout"] for r in samples),
                simple_pct=round(100*sum(r["simple_gain"] for r in simple)/
                                 sum(r["base"] for r in simple),4) if simple else "")
    for k in ("alternatives","faster","equal","slower","timeout","local_faster","local_backfire",
              "late_but_wins","peers_later","peers_wait_more"):
        result[k]=sum(r[k] for r in rows)
    assert result["alternatives"]==sum(result[k] for k in ("faster","equal","slower","timeout"))
    return result


def branch_pairs(folder):
    """补充比较同一布局和配对下的两份分支，不把分支当作独立布局。"""
    matched=defaultdict(lambda:defaultdict(list))
    for r in read(folder/"options.csv"):
        if r["wave"]=="first":
            matched[r["layout"],r["level"],r["op"]][r["variant"]].append(r)
    comparisons=[]
    for (layout,level,op),draws in matched.items():
        a,b=draws["draw0"],draws["draw1"]
        assert len(a)==len(b)==4
        assert all(x[k]==y[k] for x,y in zip(a,b) for k in ("task","module","slow","center2"))
        def scores(rows):
            return {r["module"]:r["finish"] for r in rows if r["finish"]>0}
        x,y=scores(a),scores(b)
        baseline=a[0]["finish"]+b[0]["finish"]
        ideal=min(x.values())+min(y.values())
        shared=min(x[k]+y[k] for k in x.keys() & y.keys())
        assert ideal<=shared<=baseline
        comparisons.append(dict(layout=layout,level=level,op=op,cohort=cohort(a[0]),
                                separate_gain=baseline-ideal,shared_gain=baseline-shared,
                                no_common_best=int(shared>ideal)))
    write(folder/"paired_draws.csv",comparisons)
    # 两份分支必须选同一工位，同一轮也只允许改一个操作。
    pairs=defaultdict(list)
    for r in comparisons:
        pairs[r["layout"],r["level"]].append(r)
    scores=defaultdict(list)
    for r in read(folder/"inputs.csv"):
        scores[r["layout"],r["level"]].append(r["base"])
    assert pairs.keys()==scores.keys()
    stats=[]
    for name in ("all","original","held"):
        selected={k:rows for k,rows in pairs.items() if name=="all" or rows[0]["cohort"]==name}
        total=sum(sum(scores[k]) for k in selected)
        stats.append(dict(group=name,inputs=2*len(selected),decisions=sum(map(len,selected.values())),
                          no_common_best=sum(r["no_common_best"] for rows in selected.values() for r in rows),
                          shared_avg_pct=round(100*sum(mean(r["shared_gain"] for r in rows)
                              for rows in selected.values())/total,4),
                          shared_max_pct=round(100*sum(max(r["shared_gain"] for r in rows)
                              for rows in selected.values())/total,4)))
    write(folder/"shared.csv",stats)


def report(folder,results):
    first=[r for r in results if r["wave"]=="first"]
    later=[r for r in results if r["wave"]=="later"]
    inputs=defaultdict(list)
    for r in first:
        inputs[key(r)].append(r)
    write(folder/"by_input.csv",[per_input(rows) for rows in inputs.values()])
    subsets={"all":first,"original":[r for r in first if r["cohort"]=="original"],
             "held":[r for r in first if r["cohort"]=="held"]}
    for tag in ("all","original","held"):
        subset=subsets[tag]
        for level in ("old",0,1,2):
            subsets[f"{tag}_level{level}"]=[r for r in subset if r["level"]==level]
        for n in (9,12,15,25):
            subsets[f"{tag}_n{n}"]=[r for r in subset if r["n"]==n]
        subsets[f"{tag}_parallel"]=[r for r in subset if r["n"]!=12]
    subsets["retry"]=[r for r in later if r["task"].startswith("check_")]
    subsets["merge"]=[r for r in later if r["task"].startswith("mix_")]
    assert len(subsets["retry"])+len(subsets["merge"])==len(later)
    write(folder/"summary.csv",[summarize(name,rows) for name,rows in subsets.items() if rows])
    layouts=defaultdict(list)
    for r in first:
        layouts[r["layout"]].append(r)
    write(folder/"by_layout.csv",[summarize(name,rows) for name,rows in layouts.items()])


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("请启用断言")
    folder=Path(sys.argv[1])
    report(folder,audit(folder))
    branch_pairs(folder)
