"""核对地图更新、搜索入口与单滴保留计数的补充对照。"""
from collections import Counter, defaultdict
from statistics import mean
import gzip
import csv
from wait_cohort import OUT, read, write, THRESHOLDS, interval


def event_key(r):
    return r["layout"], r["level"], r["draw"], r["drop"], r["start"]


def collect(group):
    events = {event_key(r):r for r in read(OUT/f"{group}_events.csv")}
    checks = defaultdict(list)
    counters = {}
    for i in range(4):
        for r in read(OUT/f"{group}_counter_{i}.csv"):
            k = event_key(r)
            assert k in events and k not in counters and r["R"] == events[k]["finish"]
            assert r["K"] > 0 and (r["saves"] or (r["R"] == r["K"] and r["length_K"] == events[k]["length"]))
            counters[k] = r
        path = OUT/f"{group}_detail_{i}.csv"
        packed = path.with_suffix(".csv.gz")
        if path.exists():
            packed.write_bytes(gzip.compress(path.read_bytes(), compresslevel=5, mtime=0))
        with gzip.open(packed,"rt",encoding="ascii",newline="") as stream:
            for r in csv.DictReader(stream):
                k = r["layout"],r["level"],int(r["draw"]),int(r["id"])
                checks[k].append((int(r["step"]),r["action"],int(r["value"])))
    assert events.keys() == counters.keys()
    rows = []
    for k,r in events.items():
        c = counters[k]
        actions = [(t,a,v) for t,a,v in checks[k[:-1]] if k[-1] <= t < k[-1]+r["length"]]
        counts = Counter(a for t,a,v in actions)
        assert counts["search"] == counts["open"] == r["search_fail"]+r["search_found"]
        assert sum(a=="search" and v==0 for t,a,v in actions) == r["search_fail"]
        resets = [v for t,a,v in actions if a=="reset"]
        rows.append(dict(**c, length=r["length"], shorter=r["length"]-c["length_K"],
                         gain=c["R"]-c["K"], resets=len(resets), max_reset=max(resets, default=0),
                         closed=counts["closed"], bfs=counts["search"], found=r["search_found"]))
    write(OUT/f"{group}_counter.csv",rows)
    results = []
    split = []
    for h in THRESHOLDS:
        sample = [r for r in rows if r["length"]>=h]
        def entry(r):
            if r["found"]:
                return "found"
            if r["bfs"]:
                return "no_path"
            return "only_closed" if r["closed"] else "no_check"
        for gate in ("no_check","only_closed","no_path","found"):
            part = [r for r in sample if entry(r)==gate]
            if part:
                split.append(dict(h=h,gate=gate,n=len(part),shorter=sum(r["shorter"]>0 for r in part),
                                  saved=round(mean(r["gain"] for r in part),3)))
        layouts = {name:[0,0] for name in {r["layout"] for r in read(OUT/f"{group}_runs.csv")}}
        for r in sample:
            t=layouts[r["layout"]]
            t[0] += r["gain"]
            t[1] += 1
        lo, hi = interval(layouts,lambda a,b:a/b if b else None)
        results.append(dict(h=h,n=len(sample),reset=sum(r["resets"]>0 for r in sample),
             no_check=sum(not (r["closed"]+r["bfs"]) for r in sample),
             no_check_reset=sum(not (r["closed"]+r["bfs"]) and r["resets"]>0 for r in sample),
             only_closed=sum(not r["bfs"] and r["closed"]>0 for r in sample),
             no_path=sum(r["bfs"]>0 and not r["found"] for r in sample),
             found=sum(r["found"]>0 for r in sample),
             saves=sum(r["saves"]>0 for r in sample),shorter=sum(r["shorter"]>0 for r in sample),
             longer=sum(r["shorter"]<0 for r in sample), same=sum(r["shorter"]==0 for r in sample),
             reduced=round(mean(r["shorter"] for r in sample),3),
             shorter_but_slower=sum(r["shorter"]>0 and r["gain"]<0 for r in sample),
             faster=sum(r["gain"]>0 for r in sample),slower=sum(r["gain"]<0 for r in sample),
             equal=sum(r["gain"]==0 for r in sample),
             mean_gain=round(mean(r["gain"] for r in sample),3),lo=lo,hi=hi))
    write(OUT/f"{group}_counter_summary.csv",results)
    write(OUT/f"{group}_counter_split.csv",split)


if __name__=="__main__":
    for group in ("look","unseen26"):
        collect(group)
