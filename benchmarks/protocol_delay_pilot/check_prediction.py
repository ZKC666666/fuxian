"""按布局核对选择与整场效果。单次改选只计胜负，不汇总成节步率。"""
from collections import defaultdict
from math import ceil
from pathlib import Path
import sys

from check_impact import read, write
from audit_stalls import points, suffix
from check_site_replay import key
from freeze_prediction import SIZES, verify
from summarize_preview import interval, mean_us, over

METHODS = "NUKSJ"


def case(row):
    return (*key(row), row["site"])


def ranking(option, method):
    drop, length, opened, remaining, exposure = option
    return (-(method in "UJ")*opened, -(method in "KJ")*remaining,
            (method in "SJ")*exposure, length, drop)


def validate(folder):
    inputs = {key(r):r for r in read(folder/"inputs.csv")}
    rows = list(read(folder/"runs.csv"))
    runs = {case(r):r for r in rows}
    assert len(rows) == len(runs) == 2*len(inputs)
    assert runs.keys() == {(*k,site) for k in inputs for site in "BC"}
    waves, log = {}, defaultdict(list)
    for k,r in runs.items():
        r["n"] = inputs[k[:3]]["n"]
        assert waves.setdefault((k[0],k[2],k[3]),r["wave"]) == r["wave"]
        assert len(r["wave"].split()) == 2*r["n"]
        assert all(r[m] == -1 or 1 <= r[m] <= 500 for m in METHODS)
        for m in "NJ":
            ns = list(map(int,r[m.lower()+"_ns"].split()))
            assert len(ns) == (500 if r[m] < 0 else r[m]) and min(ns) >= 0
            r[m+"_t"] = ns
    for e in read(folder/"events.csv"):
        k = case(e)
        assert e["index"] == len(log[k]) and 1 <= e["tick"] <= len(runs[k]["N_t"])
        assert not log[k] or log[k][-1]["tick"] < e["tick"]
        opts = [tuple(map(int,v.split("/"))) for v in e["options"].split()]
        assert len({v[0] for v in opts}) == len(opts)
        assert all(i>0 and length>0 and opened>=0 and remaining>=0 and 0<=risk<=12
                   for i,length,opened,remaining,risk in opts)
        e["multi"] = len(opts)>1
        e["release"] = any(o[2]>0 for o in opts)
        results = {}
        for m in METHODS:
            expected = min(opts,key=lambda o:ranking(o,m))[0] if opts else 0
            assert e[m] == expected
            finish = e["finish_"+m]
            assert finish == -1 or 1 <= finish <= 500
            assert results.setdefault(expected,finish) == finish
        assert e["finish_N"] == runs[k]["N"]
        log[k].append(e)
    for k,r in runs.items():
        assert r["tries"] == len(log[k])
        for m in "UKSJ":
            if all(e[m] == e["N"] for e in log[k]):
                assert r[m] == r["N"]
                if m == "J":
                    assert r["j_tries"] == r["tries"]
    return runs,log


def comparison(pairs):
    common = [(k,a,b) for k,a,b in pairs if a>0 and b>0]
    return dict(common=len(common),faster=sum(a>b for _,a,b in common),
                same=sum(a==b for _,a,b in common),slower=sum(a<b for _,a,b in common),
                rescued=sum(a<0<b for _,a,b in pairs),lost=sum(b<0<a for _,a,b in pairs))


def diagnosis(folder, runs):
    """从超时的逐步记录提取末段周期，并用原来的两段相等条件核查检测范围。"""
    failures = {k for k,r in runs.items() if r["N"] < 0}
    if not failures:
        return
    d = folder/"diagnostic"
    if not (d/"runs.csv").exists():
        print("Run --prediction-failures to audit timeouts.")
        return
    replay = {case(r):r for r in read(d/"runs.csv")}
    assert replay.keys() == failures
    pulses, pending = defaultdict(list), defaultdict(list)
    for p in read(d/"pulses.csv"):
        assert p["tick"] == len(pulses[case(p)])+1
        pulses[case(p)].append(points(p["positions"]))
    for r in read(d/"unfinished.csv"):
        pending[case(r)].append(r["id"])
    assert pulses.keys() == failures
    result, sample = [], []
    for k in sorted(failures):
        assert replay[k]["N"] == -1 and replay[k]["tries"] == runs[k]["tries"]
        positions = pulses[k]
        assert len(positions) == 500
        start, period = suffix(positions)
        if not period:
            print("No repeated global suffix",k)
            continue
        prefix = dict(zip(("layout","variant","level","site"),k))
        for drop in pending[k]:
            seq = [p.get(drop) for p in positions[start-1:]]
            hits = sum(seq[i-2*p:i-p] == seq[i-p:i] and len(set(seq[i-p:i]))>1
                       for p in range(2,13) for i in range(2*p,len(seq)+1))
            result.append(dict(**prefix,drop=drop,start=start,period=period,
                               full_periods=len(seq)//period,moving_short_matches=hits))
            for i,(x,y) in enumerate(seq[:period]):
                sample.append(dict(**prefix,drop=drop,tick=start+i,x=x,y=y))
    if result:
        write(d/"repetition.csv",result)
        write(d/"one_period.csv",sample)


def summarize(folder):
    runs,log = validate(folder)
    diagnosis(folder,runs)
    policies,changes,clocks = [],[],[]
    groups = defaultdict(list)
    for k,r in runs.items():
        for group in ("all","n"+str(r["n"]),k[3]):
            groups[group].append(k)
    for label,keys in groups.items():
        events = [(k,e) for k in keys for e in log[k]]
        for m in METHODS:
            pairs = [(k,runs[k]["N"],runs[k][m]) for k in keys]
            shared = [t for t in pairs if min(t[1:])>0]
            base = sum(a for _,a,b in shared)
            gain = sum(a-b for _,a,b in shared)
            lo,hi = interval(shared) if label=="all" and m!="N" else ("","")
            policies.append(dict(group=label,method=m,cases=len(keys),done=sum(b>0 for _,a,b in pairs),
                total=sum(b for _,a,b in pairs if b>0),base=base,saved=gain,
                pct=round(100*gain/base,4) if base else "",lo=lo,hi=hi,**comparison(pairs)))
            if m in "NJ":
                ns = sorted(t for k in keys for t in runs[k][m+"_t"])
                clocks.append(dict(group=label,method=m,steps=len(ns),mean_us=mean_us(ns),
                      p99_us=ns[ceil(.99*len(ns))-1]/1000,over=over(ns),
                      tries=sum(runs[k]["tries" if m=="N" else "j_tries"] for k in keys)))
            if m=="N":
                continue
            changed = [(k,e["finish_N"],e["finish_"+m]) for k,e in events if e[m]!=e["N"]]
            changes.append(dict(group=label,method=m,alerts=len(events),
                      multi=sum(e["multi"] for k,e in events),release=sum(e["release"] for k,e in events),
                      switches=len(changed),layouts=len({k[0] for k,a,b in changed}),**comparison(changed)))
    for name,rows in (("online",policies),("changes",changes),("timing",clocks)):
        write(folder/(name+".csv"),rows)
    print(folder.name,len(runs),"cases,",len([e for group in log.values() for e in group]),"events")


if __name__ == "__main__":
    root = Path(sys.argv[1])
    verify(root)
    for name in sys.argv[2:] or SIZES:
        summarize(root/name)
