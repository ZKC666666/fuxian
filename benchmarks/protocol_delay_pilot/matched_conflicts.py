"""复查同布局同配对在最早检测输入到达前，四份抽样的历史是否真的一致。"""
from collections import defaultdict
from check_impact import read, write
from check_site_replay import key
from trace_effects import Route


def history_to(row,stop):
    prefix=[]
    for raw in row["routes"].split():
        route=Route.decode(raw)
        if route.issued<stop:
            prefix.append((route.issued,route.start,route.target,route.path[:stop-route.issued]))
    return prefix


def matched(folder,records):
    cut={}
    for r in read(folder/"baseline.csv"):
        n=r["n"]
        k=r["layout"],r["level"]
        arrivals=list(map(int,r["arrivals"].split()))
        cut[k]=min(cut.get(k,501),min(arrivals[2*n:3*n]))
    reference={}
    for r in read(folder/"paths.csv"):
        if r["index"]:
            continue
        k=r["layout"],r["level"]
        prefix=history_to(r,cut[k])
        assert reference.setdefault(k,prefix)==prefix
    effects={(key(r),r["index"]):r for r in records}
    same=defaultdict(dict)
    for e in read(folder/"events.csv"):
        if e["tick"]>=cut[e["layout"],e["level"]]:
            continue
        identity=tuple(v for f,v in e.items() if f not in ("variant","arrivals","finish"))
        r=effects[key(e),e["index"]]
        assert e["variant"] not in same[identity]
        same[identity][e["variant"]]=r
    results=[]
    for trials in same.values():
        assert len(trials)==4
        r=trials["draw0"]
        out={f:r[f] for f in ("layout","level","index","tick","a","b")}
        for f in ("neighbors","active","covered_R","covered_S","sync","farther"):
            assert all(v[f]==r[f] for v in trials.values())
        gains=[trials["draw"+str(i)]["gain"] for i in range(4)]
        out.update({f"draw{i}":g for i,g in enumerate(gains)})
        out["save10"]=sum(g>=10 for g in gains)
        out["cost10"]=sum(g<=-10 for g in gains)
        out["opposite"]=int(max(gains)>=10 and min(gains)<0)
        results.append(out)
    write(folder/"matched.csv",results)
    print("matched, any large gain, all four, opposite, both large:",
          len(results),sum(x["save10"]>0 for x in results),sum(x["save10"]==4 for x in results),
          sum(x["opposite"] for x in results),sum(min(x["save10"],x["cost10"])>0 for x in results))
