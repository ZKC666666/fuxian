"""核对回放、历史输入、旧策略和每轮记录。主表取第一个正式轮，计时合并四轮。"""
from math import ceil
from pathlib import Path
from statistics import mean
import sys

from evaluate_priority import read, save, key

METHODS = ("ordered", "solo", "reachable", "cross")
ROUNDS = range(1, 5)


def check_incident(folder):
    rows = list(read(folder/"incident.csv"))
    assert len(rows) == 4
    old = list(read(Path("diagnosis/moves.csv")))
    new = list(read(folder/"incident_moves.csv"))

    def prefix(trace, variant, column, value):
        return [(r["step"], r["id"], r["from"], r["to"]) for r in trace
                if r["variant"] == variant and r[column] == value and int(r["step"]) <= 11]

    for variant in ("draw0", "draw1"):
        reference = prefix(old, variant, "arm", "third")
        assert reference
        for method, pair, covered in [("ordered", ("22", "27"), "489"),
                                      ("reachable", ("27", "22"), "0")]:
            assert prefix(new, variant, "method", method) == reference
            row, = [r for r in rows if r["variant"] == variant and r["method"] == method]
            assert (row["first_leader"], row["first_waiter"]) == pair
            assert row["covered_ticks"] == covered
            if method == "ordered":
                assert row["finish"] == "-1"
            else:
                assert 0 < int(row["arrival27"]) < int(row["arrival22"]) <= int(row["finish"])


def load_runs(folder):
    archive = Path("conflict_results")
    old = {key(r): r for r in read(archive/"inputs.csv")}
    baseline = {key(r): int(r["original"]) for r in read(archive/"outcomes.csv")}
    inputs = list(read(folder/"inputs.csv"))
    assert len(inputs) == len(old) == 64 and {key(r) for r in inputs} == old.keys() == baseline.keys()
    for r in inputs:
        assert all(old[key(r)][k] == v for k, v in r.items()), key(r)
    runs = {}
    for row in read(folder/"runs.csv"):
        case, method, rep = key(row), row["method"], int(row["round"])
        index = (case, method, rep)
        assert index not in runs and method in METHODS and rep in range(5)
        assert row["n"] == old[case]["n"]
        r = {k: int(row[k]) for k in ("finish", "paired", "covered", "requests", "decisions")}
        r["time"] = list(map(int, row["times_ns"].split()))
        finish = r["finish"]
        assert finish == -1 or 1 <= finish <= 500
        assert 0 <= r["covered"] <= r["paired"] <= r["decisions"] <= (500 if finish == -1 else finish)
        assert len(r["time"]) == r["decisions"] and min(r["time"]) >= 0
        if method == "ordered":
            assert finish == baseline[case], index
        else:
            assert r["covered"] == 0
        if method in ("solo", "cross"):
            assert r["paired"] == 0
        if method != "cross":
            assert r["requests"] == 0
        runs[index] = r
    assert len(runs) == 64 * 4 * 5
    for case in old:
        for method in METHODS[:-1]:
            for field in ("finish", "paired", "covered"):
                assert len({runs[case, method, i][field] for i in range(5)}) == 1, (case, method, field)
    return old, runs


def compare(results, ref, test):
    pairs = [(r[ref], r[test]) for r in results]
    matched = [a-b for a, b in pairs if a > 0 and b > 0]
    return dict(reference=ref, test=test, recovered=sum(a < 0 < b for a,b in pairs),
                lost=sum(b < 0 < a for a,b in pairs), both_timeout=sum(max(a,b) < 0 for a,b in pairs),
                matched=len(matched), faster=sum(d > 0 for d in matched), tied=matched.count(0),
                slower=sum(d < 0 for d in matched), saved=sum(matched))


def summarize(scope, cases, runs, method):
    main = [runs[c, method, 1] for c in cases]
    steps = [r["finish"] for r in main if r["finish"] > 0]
    times = sorted(t for c in cases for i in ROUNDS for t in runs[c, method, i]["time"])
    over = sum(t > 250000 for t in times)
    return dict(scope=scope, method=method, inputs=len(cases), done=len(steps),
                mean_steps=round(mean(steps), 3), paired=sum(r["paired"] for r in main),
                covered=sum(r["covered"] for r in main), requests=sum(r["requests"] for r in main),
                calls=len(times), mean_us=round(mean(times)/1000, 3),
                p95_us=times[ceil(.95*len(times))-1]/1000, over=over,
                over_pct=round(100*over/len(times), 3), peak_us=times[-1]/1000)


def report(folder):
    check_incident(folder)
    inputs, runs = load_runs(folder)
    results, common = [], []
    for case, meta in inputs.items():
        main = {m: runs[case, m, 1]["finish"] for m in METHODS}
        if min(main.values()) > 0:
            common.append(case)
        cross = {f"cross_r{i}": runs[case, "cross", i]["finish"] for i in (2, 3, 4)}
        results.append(dict(layout=case[0], variant=case[1], n=meta["n"], **main, **cross,
                            cross_requests=runs[case, "cross", 1]["requests"]))
    save(folder/"outcomes.csv", results)
    triggers = []
    for requested in (False, True):
        subset = [r for r in results if (r["cross_requests"] > 0) == requested]
        triggers.append(dict(requested=int(requested), inputs=len(subset),
                             requests=sum(r["cross_requests"] for r in subset),
                             done=sum(r["cross"] > 0 for r in subset),
                             timeout=sum(r["cross"] < 0 for r in subset)))
    save(folder/"cross_requests.csv", triggers)
    comparisons = [(METHODS[0], m) for m in METHODS[1:]] + [("solo", "reachable"), ("reachable", "cross")]
    save(folder/"comparison.csv", [compare(results, a, b) for a,b in comparisons])
    save(folder/"summary.csv", [summarize(scope, cases, runs, method)
         for scope, cases in [("all", inputs), ("common", common)] for method in METHODS])
    save(folder/"by_size.csv", [dict(n=n, **{m: sum(r["n"] == str(n) and r[m] > 0 for r in results)
         for m in METHODS}) for n in (9, 12, 15, 25)])
    rounds = []
    for i in ROUNDS:
        for m in METHODS:
            values = [runs[c, m, i]["finish"] for c in inputs]
            rounds.append(dict(round=i, method=m, done=sum(x > 0 for x in values),
                               sum_completed_steps=sum(x for x in values if x > 0),
                               changed_vs_first=sum(runs[c, m, i]["finish"] != runs[c, m, 1]["finish"]
                                                    for c in inputs)))
    save(folder/"rounds.csv", rounds)
    print(f"Verified both incident replays and {len(runs)} runs. Common inputs: {len(common)}.")


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Run without -O to enable validation.")
    report(Path(sys.argv[1]) if len(sys.argv) > 1 else Path("yield_results"))
