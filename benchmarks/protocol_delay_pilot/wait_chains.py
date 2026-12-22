"""检查原地等待。只标记实际看到的受阻关系，不推断所有邻格都走不通。"""
from collections import Counter, defaultdict

THRESHOLDS=(4,8,16)


def segments(ticks):
    ticks=sorted(ticks)
    first=last=ticks[0]
    for t in ticks[1:]:
        if t!=last+1:
            yield first,last
            first=t
        last=t
    yield first,last


def record_waits(run,events,routes,wait_names):
    counts=Counter()
    grouped=defaultdict(list)
    for (t,d),e in events.items():
        r=routes[d]
        assert r["issued"]<=t<=r["arrived"]
        counts[d,wait_names[e["reason"]]]+=1
        if e["reason"]!=2:
            continue
        grouped["current",d,0,0].append(t)
        # 三滴均有在途任务，前两滴各有唯一的、挡住所有降价邻格的液滴。
        b=e["common"]
        if not isinstance(b,int) or b!=e["active"]:
            continue
        second=events.get((t,b))
        if not second or second["reason"]!=2:
            continue
        c=second["common"]
        if isinstance(c,int) and c==second["active"] and c!=d:
            grouped["chain",d,b,c].append(t)
    for d,r in routes.items():
        assert all(r[k]==counts[d,k] for k in wait_names)
    for (kind,d,b,c),ticks in grouped.items():
        for first,last in segments(ticks):
            length=last-first+1
            for threshold in THRESHOLDS:
                if length>=threshold:
                    key=kind+str(threshold)
                    routes[d][key]=routes[d].get(key,0)+length
            if length>=min(THRESHOLDS):
                yield dict(run=run,kind=kind,drop=d,b=b,c=c,first=first,last=last,length=length)
