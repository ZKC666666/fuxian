"""新布局的三组等待对照，保留超时并逐例比较。"""
from collections import defaultdict
from math import ceil
from pathlib import Path
from statistics import mean
import sys

from check_impact import read, write
from check_site_replay import key
from check_swap import compare, LIMIT
from summarize_preview import mean_us, over
from verify_trace import verify_inputs


def load(root):
    samples = verify_inputs(root)
    runs = defaultdict(dict)
    for r in read(root/"runs.csv"):
        k, m = key(r),r["method"]
        assert k in samples and m in ("B","C","D") and m not in runs[k]
        assert r["n"]==samples[k]["n"]
        assert r["finish"]==-1 or 3<=r["finish"]<=LIMIT
        assert 0<=r["alarms"]<=r["moving"]<=r["seen"]<=r["n"]
        assert 0<=r["holds"]<=r["moving"] and (r["first"]>0)==(r["holds"]>0)
        if m=="C":
            assert r["holds"]<=r["alarms"]
        if m=="B":
            assert not r["seen"]
        elif r["finish"]>0:
            assert r["seen"]==r["n"]
        r["times"]=list(map(int,r["cycles_ns"].split()))
        assert len(r["times"])==(r["finish"] if r["finish"]>0 else LIMIT)
        assert min(r["times"])>=0
        runs[k][m]=r
    assert runs.keys()==samples.keys()
    for block in runs.values():
        assert set(block)==set("BCD")
        assert len({v["modules"] for v in block.values()})==1
        assert all(v["holds"] or v["finish"]==block["B"]["finish"] for v in block.values())
    return runs


def performance(rows):
    steps=sorted(t for r in rows for t in r["times"])
    ok=sorted(r["finish"] for r in rows if r["finish"]>0)
    return dict(cases=len(rows),done=len(ok),total=sum(ok),
                worst10=round(mean(ok[-ceil(len(ok)/10):]),3) if ok else "",
                changed=sum(r["holds"]>0 for r in rows),holds=sum(r["holds"] for r in rows),
                steps=len(steps),mean_us=mean_us(steps),p99_us=steps[ceil(.99*len(steps))-1]/1000,
                over=over(steps))


def report(root):
    runs=load(root)
    tables, comparisons = [],[]
    for n in (0,15,16):
        subset = {k:v for k,v in runs.items() if not n or v["B"]["n"]==n}
        for m in "BCD":
            tables.append(dict(n=n,method=m,**performance([b[m] for b in subset.values()])))
        for ref,test in ("BC","BD","DC"):
            pairs=[(k,v[ref]["finish"],v[test]["finish"]) for k,v in subset.items()]
            comparisons.append(dict(n=n,ref=ref,test=test,**compare(pairs,"trace")))
    write(root/"performance.csv",tables)
    write(root/"paired.csv",comparisons)
    print("Verified 512 paired inputs.")


if __name__=="__main__":
    report(Path(sys.argv[1]))
