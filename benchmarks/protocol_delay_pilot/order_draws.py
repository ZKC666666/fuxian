"""探索性核查。在首个检测输入到达之前，比较同一选择在四份分支下的效果。"""
from collections import defaultdict
from check_impact import read, write
from check_site_replay import key
from check_swap import compare
from verify_order import FOLDER


def matched_draws(bases):
    cutoffs = {}
    for (layout,_,level),r in bases.items():
        n = r["n"]
        t = min((v for v in r["times"][2*n:3*n] if v>0),default=501)
        k = layout,level
        cutoffs[k] = min(cutoffs.get(k,501),t)
    choices = defaultdict(dict)
    for row in read(FOLDER/"events.csv"):
        layout,draw,level = key(row)
        if row["tick"]>=cutoffs[layout,level]:
            continue
        sig = tuple(v for f,v in row.items() if f not in ("variant","arrivals","finish"))
        choices[sig][draw] = row
    results = []
    for same in choices.values():
        assert len(same)==4
        sample = same["draw0"]
        data = {f:sample[f] for f in ("layout","level","index","tick","a","b")}
        gains=[]
        for draw,r in sorted(same.items()):
            base = bases[key(r)]["finish"]
            if min(base,r["finish"])>0:
                gains.append(base-r["finish"])
                data[draw]=gains[-1]
            else:
                data[draw]=""
        data["common"]=len(gains)
        data["reversal"]=int(min(gains,default=0)<0<max(gains,default=0))
        results.append(data)
    write(FOLDER/"early_draws.csv",results)
    return results


def reuse(bases, early):
    """只在同一接线的四份抽样内留一验证，不训练跨布局模型。"""
    by_wire = defaultdict(list)
    for row in early:
        assert row["common"]==4
        by_wire[row["layout"],row["level"]].append(row)
    draws = ["draw"+str(i) for i in range(4)]
    selection = []
    for (layout,draw,level),base in bases.items():
        assert base["finish"]>0
        candidates = [dict(index=0, tick=0, a=0, b=0, **dict.fromkeys(draws,0))]
        candidates.extend(sorted(by_wire[layout,level],key=lambda r:r["index"]))
        # 平局先不换，其次取最早的冲突。留出的抽样只用于评分。
        train = [d for d in draws if d!=draw]
        picked = max(candidates,key=lambda r:sum(r[d] for d in train))
        common = max(candidates,key=lambda r:sum(r[d] for d in draws))
        best = max(candidates,key=lambda r:r[draw])
        ref = base["finish"]
        selection.append(dict(layout=layout,variant=draw,level=level,R=ref,events=len(candidates)-1,
                              chosen=picked["index"],tick=picked["tick"],a=picked["a"],b=picked["b"],
                              training_gain=sum(picked[d] for d in train),gain=picked[draw],
                              held=ref-picked[draw],shared_best=ref-common[draw],each_best=ref-best[draw]))
    write(FOLDER/"reuse.csv",selection)
    summary=[]
    for panel in (0,1,2):
        rows=[r for r in selection if not panel or 1+(int(r["layout"].split("_")[1])>=24016)==panel]
        for method in ("held","shared_best","each_best"):
            pairs=[(key(r),r["R"],r[method]) for r in rows]
            summary.append(dict(panel=panel,method=method,**compare(pairs,"order")))
    write(FOLDER/"reuse_summary.csv",summary)
