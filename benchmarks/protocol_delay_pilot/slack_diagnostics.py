"""复核时间余量、强制暂停及未完成的轨迹。"""
from collections import defaultdict
from statistics import median

from check_impact import read, write
from check_site_replay import ROOT, key
from trace_effects import load_history


def numbers(value):
    return list(map(int, str(value).split()))


def margins(arrival, finish):
    n = len(arrival) // 4
    assert len(arrival) == 4*n and max(arrival[3*n:]) == finish-1
    tasks = [finish-1-t for t in arrival[3*n:]]
    inputs = []
    for i, slack in enumerate(tasks):
        pair = arrival[2*i:2*i+2]
        inputs.extend(slack + max(pair) - a for a in pair)
    return inputs + tasks + tasks


def distribution(group, kind, values):
    return dict(group=group, kind=kind, total=len(values), median=median(values),
                zero=values.count(0), lt5=sum(v < 5 for v in values), ge5=sum(v >= 5 for v in values))


def history(folder):
    old = ROOT / "trace_results"
    runs = load_history(old)
    records, summary = [], []
    pools = defaultdict(list)
    for (layout, level, flip, method), run in runs.items():
        slack = margins([r.arrival for r in run.routes], run.finish)
        n = run.n
        group = "original" if flip == -1 else "flipped"
        pools[group, "input"].extend(slack[:2*n])
        pools[group, "task"].extend(slack[3*n:])
        records.append(dict(layout=layout, level=level, flip=flip, method=method,
                            task=" ".join(map(str, slack[3*n:])), inputs=" ".join(map(str, slack[:2*n]))))
    for (group, kind), values in pools.items():
        summary.append(distribution(group, kind, values))
    reversals = []
    for r in read(old / "reversals.csv"):
        flip = -1 if r["orig"] < r["changed"] else r["flip"]
        fast = runs[r["layout"], r["level"], flip, r["method"]]
        assert fast.finish-1-fast.end[r["final"]].arrival == r["slack"]
        reversals.append(r["slack"])
    assert len(reversals) == 87
    summary.append(distribution("reversal_fast", "task", reversals))
    write(folder/"historical.csv", records)
    write(folder/"margins.csv", summary)


def pause_check(folder, base):
    groups = defaultdict(list)
    seen = set()
    for r in read(folder/"delays.csv"):
        k, band = key(r), r["band"]
        assert (k, band) not in seen and k[1] == "draw0"
        seen.add((k, band))
        a, slack, finish = base[k]
        n = len(a)//4
        ids = sorted(range(1, 2*n+1), key=slack.__getitem__)
        d = ids[{"min":0, "middle":n, "max":-1}[band]]
        assert (d, slack[d], a[d], finish) == (r["drop"], r["slack"], r["arrival"], r["base"])
        assert 1 <= r["withheld"] <= 5 and r["finish"] > 0 and r["delayed"] >= r["first"]+5
        for group in (band, "slack0" if slack[d] == 0 else "slack1_4" if slack[d] < 5 else "slack5plus"):
            groups[group].append(r)
    assert len(seen) == 192
    summary = []
    for group, rows in groups.items():
        delta = [r["finish"]-r["base"] for r in rows]
        predicted = [max(0, 5-r["slack"]) for r in rows]
        summary.append(dict(group=group, total=len(rows), slack=median(r["slack"] for r in rows),
                            intercepted=median(r["withheld"] for r in rows),
                            arrival_delta=median(r["delayed"]-r["arrival"] for r in rows),
                            faster=sum(x<0 for x in delta), same=delta.count(0), slower=sum(x>0 for x in delta),
                            exact=sum(x==y for x,y in zip(delta,predicted)), minimum=min(delta), maximum=max(delta)))
    write(folder/"pause_summary.csv", summary)


def stalls(folder, expected):
    traces = defaultdict(list)
    for r in read(folder/"timeout_trace.csv"):
        rows = traces[key(r), r["method"]]
        assert r["tick"] == len(rows)+1
        rows.append(tuple(tuple(sorted(str(r[f]).split())) for f in ("moves","positions","starts","completions")))
    assert set(traces) == expected
    summary = []
    for (k,m), rows in traces.items():
        assert len(rows) == 500
        # 至少在末尾 120 步中完整重复三轮。只报告观测期，不能证明永久循环。
        period = next((p for p in range(1,41) if rows[-120:-p] == rows[-120+p:]), 0)
        start = ""
        if period:
            i = len(rows)-period
            while i and rows[i-1] == rows[i-1+period]:
                i -= 1
            start = i+1
        last = max(t for t,row in enumerate(rows,1) if row[3])
        summary.append(dict(layout=k[0], variant=k[1], level=k[2], method=m, last_completion=last,
                            period=period, start=start, end=" ".join(rows[-1][1]),
                            last_moves=" ".join(rows[-1][0])))
    if summary:
        write(folder/"stalls.csv", summary)
