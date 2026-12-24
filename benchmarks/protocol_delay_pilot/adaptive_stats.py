"""按同输入逐点配对。整套布局是重抽单位，计时以实际参与决策的步为单位。"""
from collections import defaultdict
import csv
from math import ceil
from statistics import mean
from adaptive_inputs import OUT, check
from check_impact import read, write
from stability_stats import interval

ARMS = "ABCDE"
METRICS = ("moves","waits","ge10","ge20","ge30","S_tries","S_started","S_changed",
           "J_tries","J_started","J_changed")


def key(row: dict) -> tuple:
    return row["layout"],row["variant"],row["level"]


def verified() -> dict:
    check()
    cases = {key(r):{} for r in read(OUT/"inputs.csv")}
    for r in read(OUT/"runs.csv"):
        arms = cases[key(r)]
        arm = r["arm"]
        assert arm in ARMS and arm not in arms
        assert 0<=r["finish"]<=500 and r["ge10"]>=r["ge20"]>=r["ge30"]>=0
        for h in (10,20,30):
            assert bool(r[f"ge{h}"]) == (r["peak"]>=h)
        for method, allowed in (("S","BDE"),("J","CDE")):
            tries,started,steps,changed = (r[method+"_"+f] for f in ("tries","started","steps","changed"))
            assert 0<=started<=tries and started<=steps<=4*started and 0<=changed<=steps
            assert arm in allowed or not tries
        assert r["S_tries"]+r["J_tries"]<= (r["finish"] or 500)
        arms[arm]=r
    assert len(cases)==1024 and all(set(group)==set(ARMS) for group in cases.values())
    for group in cases.values():
        for r in group.values():
            if not r["S_changed"]+r["J_changed"]:
                for field in ("finish","waits","moves","ge10","ge20","ge30"):
                    assert r[field]==group["A"][field]
    return cases


def summary(cases: dict,arm: str) -> dict:
    rows = [group[arm] for group in cases.values()]
    finished = [r["finish"] for r in rows if r["finish"]]
    return dict(arm=arm,n=len(rows),complete=len(finished),avg=round(mean(finished),5),
                capped=round(mean(r["finish"] or 500 for r in rows),5),
                **{f:sum(r[f] for r in rows) for f in METRICS},
                active=sum(r["S_changed"]+r["J_changed"]>0 for r in rows),
                runs30=sum(r["ge30"]>0 for r in rows),worst=max(r["peak"] for r in rows))


def paired(cases: dict,arm: str,base: str,name: str) -> dict:
    layouts=defaultdict(lambda:[0,0])
    capped=defaultdict(lambda:[0,0])
    gains=[]
    for (layout,_,_),group in cases.items():
        ref,alt=group[base]["finish"],group[arm]["finish"]
        capped[layout][0]+=(ref or 500)-(alt or 500)
        capped[layout][1]+=1
        if not (ref and alt):
            continue
        gains.append(ref-alt)
        layouts[layout][0]+=ref-alt
        layouts[layout][1]+=1
    lo,hi=interval(layouts,lambda saved,n:saved/n)
    cap_lo,cap_hi=interval(capped,lambda saved,n:saved/n)
    cap_gain=sum(v[0] for v in capped.values())/len(cases)
    return dict(subset=name,arm=arm,base=base,n=len(gains),
                faster=sum(v>0 for v in gains),tie=gains.count(0),slower=sum(v<0 for v in gains),
                gain=round(mean(gains),5),lo=lo,hi=hi,best=max(gains),worst=min(gains),
                better_layouts=sum(v[0]>0 for v in layouts.values()),layouts=len(layouts),
                cap_gain=round(cap_gain,5),cap_lo=cap_lo,cap_hi=cap_hi)


def latency(samples: list,arm: str,field: str) -> dict:
    n=len(samples)
    samples.sort()
    slow=sum(t>250000 for t in samples)
    return dict(arm=arm,scope=field,n=n,avg=round(mean(samples)/1000,3),
                p95=samples[ceil(n*.95)-1]/1000,p99=samples[ceil(n*.99)-1]/1000,
                over=slow,over_pct=round(100*slow/n,5),maximum=samples[-1]/1000)


def timings(cases: dict) -> list:
    values=defaultdict(list)
    seen=set()
    with (OUT/"timing.csv").open(newline="") as stream:
        for r in csv.DictReader(stream):
            k,arm=key(r),r["arm"]
            assert (k,arm) not in seen
            seen.add((k,arm))
            n=cases[k][arm]["finish"] or 500
            for field in ("routing","cycles"):
                times=list(map(int,r[field].split()))
                assert 0<len(times)<=n and min(times)>=0
                if field=="cycles":
                    assert len(times)==n
                values[arm,field].extend(times)
    assert len(seen)==5*len(cases)
    return [latency(values[arm,field],arm,field) for field in ("routing","cycles") for arm in ARMS]


def stalled(cases: dict) -> list:
    traces=defaultdict(list)
    with (OUT/"stalls.csv").open(newline="") as f:
        for r in csv.DictReader(f):
            traces[key(r),r["arm"]].append(r)
    evidence=[]
    for (k,arm),rows in traces.items():
        assert len(rows)==500 and not cases[k][arm]["finish"]
        last=max((int(r["tick"]) for r in rows if r["completions"].strip()),default=0)
        # 重复的坐标仅是可见轨迹特征，控制器内部状态可能不同。
        positions=[r["positions"].strip() for r in rows]
        period=next((p for p in range(1,41) if positions[-80:]==positions[-80-p:-p]),0)
        moves=[tuple(map(int,m.split("/"))) for r in rows[-80:] for m in r["moves"].split()]
        evidence.append(dict(layout=k[0],variant=k[1],level=k[2],arm=arm,last_complete=last,
                             final=positions[-1],period=period,tail_commands=len(moves),
                             tail_moves=sum((x,y)!=(u,v) for _,x,y,u,v in moves),
                             **{a:cases[k][a]["finish"] for a in ARMS}))
    return evidence


def main() -> None:
    cases=verified()
    write(OUT/"summary.csv",[summary(cases,a) for a in ARMS])
    write(OUT/"latency.csv",timings(cases))
    comparisons=[paired(cases,a,"A","all") for a in "BCDE"]
    comparisons.extend(paired(cases,"E",b,"all") for b in "BCD")
    for label in ("reverse","random","new15","new16"):
        subset={k:g for k,g in cases.items() if label in (k[2],k[0].split("_")[0])}
        assert len(subset)==512
        comparisons.extend(paired(subset,"E",b,label) for b in "AD")
    write(OUT/"paired.csv",comparisons)
    failures=stalled(cases)
    if failures:
        write(OUT/"timeouts.csv",failures)
    print("verified",5*len(cases),"runs")


if __name__=="__main__":
    main()
