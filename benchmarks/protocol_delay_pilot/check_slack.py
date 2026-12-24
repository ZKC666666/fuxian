"""对齐各组输入，复算基准时间余量，按整套布局统计。"""
from math import ceil
from collections import defaultdict
from pathlib import Path
from statistics import mean
import sys

from check_impact import read, write
from check_site_replay import ROOT, key
from check_swap import compare
from slack_diagnostics import history, margins, numbers, pause_check, stalls
from summarize_preview import mean_us, over
from verify_slack import verify_slack

METHODS = "RKDWPO"


def read_base(folder, inputs):
    base = {}
    for r in read(folder/"baseline.csv"):
        k = key(r)
        a, slack = numbers(r["arrival"]), numbers(r["slack"])
        assert k not in base and r["method"] == "R" and len(a) == 4*inputs[k]["n"]+1
        assert a[0] == 0 and slack == [0] + margins(a[1:], r["finish"])
        base[k] = a, slack, r["finish"]
    assert base.keys() == inputs.keys()
    return base


def load(folder, inputs, base):
    data = {k:{} for k in inputs}
    order, modules, clocks = {}, {}, {m:[] for m in METHODS}
    for r in read(folder/"runs.csv"):
        k, m, n = key(r), r["method"], r["n"]
        assert n == inputs[k]["n"] and m not in data[k] and m in METHODS
        assert modules.setdefault(k, r["modules"]) == r["modules"]
        assert m == "K" or r["saves"] == 0
        if m == "R":
            assert r["finish"] == base[k][2]
        first = numbers(r["first"])
        if m in "RK":
            assert not first and r["changed"] == 0
        else:
            assert sorted(first) == list(range(1, 2*n+1))
            if m == "O":
                assert first == sorted(range(1, 2*n+1), key=base[k][1].__getitem__)
            else:
                assert order.setdefault((k[0],k[2],m), first) == first
        ns = numbers(r.pop("cycles_ns"))
        assert r["finish"] == -1 or 0 < r["finish"] <= 500
        assert len(ns) == (500 if r["finish"] < 0 else r["finish"]) and min(ns) >= 0
        clocks[m].extend(ns)
        data[k][m] = r
    assert all(set(row) == set(METHODS) for row in data.values())
    return data, clocks


def timing(clocks, repeat):
    results = []
    for m, ns in clocks.items():
        ns.sort()
        p99 = ns[ceil(.99*len(ns))-1]
        results.append(dict(round=repeat, method=m, ticks=len(ns), mean_us=mean_us(ns),
                            p99_us=p99/1000, over_pct=over(ns), over_count=sum(t>250000 for t in ns)))
    return results


def summarize(folder, data):
    comparisons, totals, portfolios = [], [], []
    for size in (0, 15, 16):
        group = {k:row for k,row in data.items() if not size or row["R"]["n"] == size}
        for m in METHODS:
            arm = [row[m] for row in group.values()]
            done = [r["finish"] for r in arm if r["finish"]>0]
            capped = sorted(done+[500]*(len(arm)-len(done)))
            totals.append(dict(n=size, method=m, runs=len(arm), done=len(done), total=sum(done),
                               capped=sum(capped), tail10=round(mean(capped[-ceil(len(arm)/10):]),2),
                               changed=sum(r["changed"] for r in arm), saves=sum(r["saves"] for r in arm)))
        for a,b in ("RK","RD","RW","RP","RO","DP","WP","KP"):
            pairs = [(k,row[a]["finish"],row[b]["finish"]) for k,row in group.items()]
            comparisons.append(dict(n=size, ref=a, method=b, **compare(pairs, "slack")))
        for pool in ("RK","RDWP","RDWPK","RDWPKO"):
            best = [min(row[m]["finish"] for m in pool if row[m]["finish"]>0) for row in group.values()]
            ref = sum(row["R"]["finish"] for row in group.values())
            # 事后补充检查。相同接线必须共用一个策略，任一抽样超时则排除该策略。
            wiring = defaultdict(list)
            for (layout, _, level), row in group.items():
                wiring[layout,level].append(row)
            assert all(len(rows)==4 for rows in wiring.values())
            shared = sum(min(sum(row[m]["finish"] for row in rows) for m in pool
                             if all(row[m]["finish"] > 0 for row in rows)) for rows in wiring.values())
            assert sum(best) <= shared <= ref
            portfolios.append(dict(n=size, pool=pool, ref=ref, best=sum(best), saved=ref-sum(best),
                                   pct=round(100*(1-sum(best)/ref),3), shared=shared,
                                   shared_pct=round(100*(1-shared/ref),3)))
    write(folder/"summary.csv", totals)
    write(folder/"paired.csv", comparisons)
    write(folder/"selection.csv", portfolios)


def check_focus(folder):
    cases = defaultdict(dict)
    historical = {(r["layout"],r["level"],r["flip"]):r["changed"]
                  for r in read(ROOT/"trace_results"/"reversals.csv") if r["method"]=="A"}
    for r in read(folder/"focus.csv"):
        k = r["layout"],r["level"],r["flip"]
        rule = r["rule"], str(r["kept_at"])
        assert rule not in cases[k] and 0 < r["arrival"] < r["finish"]
        cases[k][rule] = r
        if r["rule"] == "R":
            assert r["finish"] == historical[k] and r["saves"] == 0
        else:
            assert r["saves"] > 0
    assert len(cases)==3
    for k, trials in cases.items():
        times = {0:["49"],14:["48"],13:["80","83","80 83"]}[k[2]]
        assert set(trials) == {("R",""),("K","")} | {("S",t) for t in times}


def main(folder, *repeats):
    inputs = verify_slack(folder)
    base = read_base(folder, inputs)
    data, clocks = load(folder, inputs, base)
    replication = timing(clocks, 1)
    check_focus(folder)
    archived = not repeats
    for i, repeat in enumerate(repeats or (folder/"repeat20",folder/"check20"), 2):
        if not archived:
            for f in ("slack/inputs.csv","focus.csv","baseline.csv","delays.csv","timeout_trace.csv"):
                assert (folder/f).read_text(encoding="utf8") == (repeat/f).read_text(encoding="utf8"), (repeat, f)
        other, clocks = load(repeat, inputs, base)
        assert other == data
        replication.extend(timing(clocks, i))
    write(folder/"replication.csv", replication)
    history(folder)
    pause_check(folder, base)
    stalls(folder, {(k,m) for k,row in data.items() for m,r in row.items() if r["finish"] < 0})
    summarize(folder, data)
    print("Validated", len(replication)//len(METHODS), "round(s), 6 arms, 192 pauses and 2952 historical traces")


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Run without -O to keep all checks enabled")
    main(*map(Path, sys.argv[1:]))
