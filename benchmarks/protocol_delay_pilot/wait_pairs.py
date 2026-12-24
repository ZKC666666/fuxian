"""仅使用原 666 个冲突的相同 8 个抽样，避免稳定收益组在回放中被重复加权。"""
from collections import defaultdict
from itertools import groupby
from statistics import mean
from mechanism_paths import paths, Route
from wait_cohort import OUT, runs, segments, THRESHOLDS, write
from mechanism_rule import OLD, key, read
from stability_stats import interval


def pair_summary():
    events = {key(r): r for r in read(OLD/"categories.csv")}
    audited = {}
    for k, finish, n, records in runs("look"):
        audited[k] = (finish, {i: (a, b, "".join("." if t<0 else "m" for t in codes))
                                for i,(a,b,codes) in records.items()})
    records = []
    for k, stream in groupby(paths(0), lambda r:(r["layout"], r["level"], int(r["variant"]))):
        origin = next(stream)
        assert int(origin["index"]) == 0
        if k[2]%16:
            continue
        finish, reference = audited.pop(k)
        assert finish == int(origin["finish"])
        base = [Route.decode(x) for x in origin["routes"].split()]
        for d, r in enumerate(base, 1):
            assert reference[d] == (r.issued, r.arrival, "".join("." if x=="." else "m" for x in r.path))
        for row in stream:
            idx = int(row["index"])
            event = events[(*k[:2],idx)]
            alternative = [Route.decode(x) for x in row["routes"].split()]
            tick = event["tick"]
            def longest(routes):
                return max([(0,0,0)] + [(size,d,r.issued+i) for d,r in enumerate(routes,1)
                           for i,size in segments([(-1 if x=="." else 1) for x in r.path])
                           if r.issued+i >= tick])
            x, xd, xt = longest(base)
            y, yd, yt = longest(alternative)
            records.append(dict(layout=k[0],level=k[1],draw=k[2],index=idx,tick=tick,a=event["a"],b=event["b"],
                                R=finish,S=int(row["finish"]),gain=finish-int(row["finish"]),
                                r_long=x,r_drop=xd,r_start=xt,s_long=y,s_drop=yd,s_start=yt))
    assert not audited and len(records)==5328
    write(OUT/"pairs.csv", records)
    table = []
    for h in THRESHOLDS:
        for a,b,label in ((1,0,"removed"),(0,1,"added"),(1,1,"both"),(0,0,"neither")):
            xs = [x for x in records if (x["r_long"]>=h)==a and (x["s_long"]>=h)==b]
            strata = {k:[0,0] for k in {x["layout"] for x in records}}
            for x in xs:
                strata[x["layout"]][0] += x["gain"]
                strata[x["layout"]][1] += 1
            lo,hi = interval(strata, lambda g,n: g/n if n else None)
            table.append(dict(h=h,group=label,cases=len(xs),layouts=sum(x[1]>0 for x in strata.values()),
                              gain=round(mean(x["gain"] for x in xs),3),lo=lo,hi=hi,
                              faster=sum(x["gain"]>0 for x in xs),same=sum(x["gain"]==0 for x in xs),
                              slower=sum(x["gain"]<0 for x in xs)))
    write(OUT/"paired_summary.csv", table)


if __name__ == "__main__":
    pair_summary()
