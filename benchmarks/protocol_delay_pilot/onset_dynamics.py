"""补充检查同一时点的依赖是否持续，并将原策略快速恢复按搜索日志再拆分。"""
from collections import defaultdict, Counter
import csv
import gzip

from onset_features import observations, OUT, BITS, write
from wait_cohort import OUT as HISTORY
from onset_stats import pct


def successes():
    found = defaultdict(set)
    for part in range(4):
        with gzip.open(HISTORY/f"unseen26_detail_{part}.csv.gz","rt",encoding="ascii") as f:
            for r in csv.DictReader(f):
                if r["action"]=="search" and int(r["value"])>0:
                    found[r["layout"],r["level"],int(r["draw"]),int(r["id"])].add(int(r["step"]))
    return found


def main():
    searches = successes()
    stats = defaultdict(Counter)
    for x, length, _ in observations("unseen26"):
        start, age, state, mask = x[4:]
        groups = ["all",state]
        if age>1 and mask & BITS["stationary"]:
            groups.append("same" if mask & BITS["same"] else "not_same")
        if age>1 and mask & BITS["linked"]:
            groups.append("linked_all" if mask & BITS["linked_all"] else "not_linked_all")
        if mask & BITS["loop"]:
            groups.append("loop")
        quick = start+length in (start+age,start+age+1)
        success = quick and any(start<=t<=start+length for t in searches.get(x[:4],()))
        for group in groups:
            c = stats[age,group]
            c["n"] += 1
            c["quick"] += quick
            c["quick_no_found"] += quick and not success
            for h in (10,20,30):
                c["ge"+str(h)] += length>=h
    out = []
    for (age,name),c in sorted(stats.items()):
        out.append(dict(age=age,group=name,**c,quick_pct=pct(c["quick"],c["n"]),
                        long_pct=pct(c["ge10"],c["n"])))
    write(OUT/"dynamics.csv",out)


if __name__=="__main__":
    main()
