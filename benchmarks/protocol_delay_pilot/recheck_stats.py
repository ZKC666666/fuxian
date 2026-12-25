"""分开报告计时、成对完成、超时、布局差异和回归。正数表示 arm 比 base 节省。"""
from collections import Counter, defaultdict
from statistics import mean
from adaptive_stats import key, latency, paired
from recheck_inputs import DEST, check_fresh, regression
from check_impact import read, write

ARMS = "CEFG"


def verify(cases):
    runs = {k:{} for k in cases}
    for r in read(DEST/"runs.csv"):
        k, a = key(r), r["arm"]
        assert a in ARMS and a not in runs[k]
        assert 0 <= r["finish"] <= 500
        assert 0 <= r["replaced"] <= r["reselected"] <= r["failed"]
        assert 0 <= r["started"] <= r["chosen"] <= r["valid"] <= r["queued"]
        assert a in "FG" or r["reselected"] == 0
        assert a == "G" or r["queued"] == 0
        assert a != "C" or r["S_tries"] == 0
        assert r["S_tries"]+r["J_tries"] <= (r["finish"] or 500)
        for m in "SJ":
            tries, started, steps, changed = (r[m+"_"+k] for k in ("tries","started","steps","changed"))
            assert 0 <= started <= tries and started <= steps <= 4*started and 0 <= changed <= steps
        assert r["ge10"] >= r["ge20"] >= r["ge30"] >= 0
        for h in (10,20,30):
            assert bool(r["ge"+str(h)]) == (r["peak"] >= h)
        runs[k][a] = r
    for arms in runs.values():
        assert set(arms) == set(ARMS)
        for a,b,trigger in (("F","E","reselected"),("G","F","chosen")):
            if not arms[a][trigger]:
                for field in ("finish","waits","moves","peak","S_started","J_started"):
                    assert arms[a][field] == arms[b][field]
    return runs


def timed(runs):
    times, totals = defaultdict(list), defaultdict(dict)
    for r in read(DEST/"timing.csv"):
        k, a = key(r), r["arm"]
        n = runs[k][a]["finish"] or 500
        for scope in ("routing","cycles"):
            samples = list(map(int,r[scope].split()))
            assert 0 < len(samples) <= n and min(samples) >= 0
            assert scope != "cycles" or len(samples) == n
            assert k not in totals[a,scope]
            totals[a,scope][k] = sum(samples)/1e6
            times[a,scope].extend(samples)
    result = []
    common = {k for k,g in runs.items() if all(r["finish"] for r in g.values())}
    for scope in ("routing","cycles"):
        for a in ARMS:
            ms = totals[a,scope]
            assert set(ms) == set(runs)
            result.append(dict(**latency(times[a,scope],a,scope), ms_all=round(mean(ms.values()),5),
                               ms_common=round(mean(ms[k] for k in common),5)))
    return result


def summarize(runs, label):
    common = [g for g in runs.values() if all(r["finish"] for r in g.values())]
    for a in ARMS:
        rows = [g[a] for g in runs.values()]
        done = [r["finish"] for r in rows if r["finish"]]
        yield dict(subset=label, arm=a, n=len(rows), done=len(done), timeouts=len(rows)-len(done),
                   percent=round(100*len(done)/len(rows),4),
                   avg_done=round(mean(done),5) if done else "",
                   capped=round(mean(r["finish"] or 500 for r in rows),5),
                   common=len(common), avg_common=round(mean(g[a]["finish"] for g in common),5) if common else "",
                   **{f:sum(r[f] for r in rows) for f in
                      ("failed","reselected","replaced","queued","valid","chosen","started","ge10","ge20","ge30")},
                   reselect_runs=sum(r["reselected"]>0 for r in rows),
                   delayed_runs=sum(r["chosen"]>0 for r in rows))


def comparison(runs, a, b, label):
    pair = paired(runs,a,b,label)
    return dict(**pair,
                rescued=sum(bool(g[a]["finish"]) and not g[b]["finish"] for g in runs.values()),
                lost=sum(bool(g[b]["finish"]) and not g[a]["finish"] for g in runs.values()),
                both_timeout=sum(not g[b]["finish"] and not g[a]["finish"] for g in runs.values()))


def inspect_stalls(runs):
    traces = defaultdict(list)
    for row in read(DEST/"stalls.csv"):
        traces[key(row),row["arm"]].append(row)
    assert set(traces) == {(k,a) for k,g in runs.items() for a,r in g.items() if not r["finish"]}
    for (k,a),rows in sorted(traces.items()):
        assert [r["tick"] for r in rows] == list(range(1,501))
        last = max((r["tick"] for r in rows if r["completions"] != ""),default=0)
        pos = [r["positions"] for r in rows]
        period = next((p for p in range(1,41) if pos[-80:]==pos[-p-80:-p]),0)
        yield dict(layout=k[0],variant=k[1],level=k[2],arm=a,last=last,period=period,
                   peak=runs[k][a]["peak"], **{m:runs[k][m]["finish"] for m in ARMS})


def main():
    regression()
    runs = verify(check_fresh())
    with (DEST/"inspect.txt").open("w",encoding="ascii") as out:
        for i,g in enumerate(runs.values()):
            if g["F"]["reselected"] or g["G"]["chosen"] or not all(r["finish"] for r in g.values()):
                print(i,file=out)
    subsets = {"all":runs}
    for label in ("new15","new16","reverse","random","420","430"):
        sub = {k:g for k,g in runs.items() if label in (k[0][:5],k[2],k[0][6:9])}
        assert len(sub) == 1024
        subsets[label] = sub
    write(DEST/"summary.csv",[r for label,s in subsets.items() for r in summarize(s,label)])
    write(DEST/"latency.csv",timed(runs))
    write(DEST/"paired.csv",[comparison(s,a,b,label) for label,s in subsets.items()
                             for a,b in ("EC","FC","FE","GC","GE","GF")])
    write(DEST/"layouts.csv",[r for name in sorted({k[0] for k in runs})
                             for r in summarize({k:g for k,g in runs.items() if k[0]==name},name)])
    stalls = list(inspect_stalls(runs))
    if stalls:
        write(DEST/"timeouts.csv",stalls)
    print("audited",len(runs)*4,"runs,",sum(r["finish"] or 500 for g in runs.values() for r in g.values()),
          "ticks, timeouts",Counter((r["layout"],r["arm"]) for r in stalls))


if __name__ == "__main__":
    main()
