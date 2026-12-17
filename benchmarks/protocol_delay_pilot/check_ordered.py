"""核对接管时刻、先行顺序及逐步耗时，按案例和方法汇总。"""
from collections import defaultdict
from csv import DictReader, DictWriter
from math import ceil
from pathlib import Path
from statistics import mean, median
import sys

METHODS = ("basic", "solo", "ordered", "cross", "reverse")
CASES = (50, 69, 75, 112, 118)


def read(path):
    with path.open(encoding="utf-8", newline="") as file:
        for row in DictReader(file):
            yield {k: int(v) if k != "method" else v for k, v in row.items()}


def key(row):
    return row["case_id"], row["rep"], row["method"]


def references():
    with open("survey/swap/runs.csv", encoding="utf-8") as f:
        previous = {int(r["case_id"]): int(r["switch_after"]) for r in DictReader(f)
                    if r["trial"] == "0" and int(r["case_id"]) in CASES}
    with open("survey/swap/events.csv", encoding="utf-8") as f:
        pair = {int(r["case_id"]): sorted(map(int, r["cycle"].split())) for r in DictReader(f)
                if r["trial"] == "0" and r["threshold"] == "0" and r["type"] == "mutual"}
    return previous, pair


def verify(folder, repeats):
    switches, pairs = references()
    runs = list(read(folder/"runs.csv"))
    expected = {(case, i, m) for case in CASES for i in range(1, repeats+1) for m in METHODS}
    assert len(runs) == len(expected) and {key(r) for r in runs} == expected
    decisions = defaultdict(list)
    for s in read(folder/"decisions.csv"):
        decisions[key(s)].append(s)
    assert expected == decisions.keys()
    for r in runs:
        k = key(r)
        case, _, method = k
        steps = decisions[k]
        assert switches[case] == r["switch_after"] and not r["gate_fallbacks"]
        assert r["finish"] == -1 or r["last_event"] == r["finish"] <= 500
        assert len(steps) == r["decisions"]
        assert [s["step"] for s in steps] == sorted({s["step"] for s in steps})
        assert r["total_ns"] == sum(s["ns"] for s in steps)
        assert r["over250"] == sum(s["ns"] > 250000 for s in steps)
        assert r["expanded"] == sum(s["expanded"] for s in steps)
        assert r["solo_searches"] == sum(s["searches"] for s in steps)
        assert all(not (s["leader"] or s["searches"] or s["expanded"])
                   for s in steps if s["step"] <= switches[case])
        assert (r["cross_requests"] > 0) == (method == "cross")
        holds = [s for s in steps if s["waiter"]]
        assert len(holds) == r["holds"]
        if method in ("ordered", "reverse"):
            order = pairs[case] if method == "ordered" else pairs[case][::-1]
            assert holds and all([s["leader"], s["waiter"]] == order for s in holds)
            assert holds[-1]["step"] - holds[0]["step"] + 1 == len(holds)
        else:
            assert not holds
    check_trace(folder, decisions, pairs)
    return runs, decisions


def check_trace(folder, decisions, pairs):
    trace = defaultdict(dict)
    for row in read(folder/"pairs.csv"):
        assert row["rep"] == 1 and row["id"] in pairs[row["case_id"]]
        path = trace[key(row), row["id"]]
        if path:
            assert path[row["step"]-1] == (row["x"], row["y"])
        path[row["step"]] = row["next_x"], row["next_y"]
    for case in CASES:
        for method in METHODS:
            k = case, 1, method
            for agent in pairs[case]:
                assert trace[k, agent]
            holds = [s for s in decisions[k] if s["waiter"]]
            if holds:
                assert holds[-1]["step"] == max(trace[k, holds[0]["leader"]])
                waiter = trace[k, holds[0]["waiter"]]
                assert len({waiter[s["step"]] for s in holds}) == 1


def stats(rows, decisions):
    done = [r["finish"] for r in rows if r["finish"] > 0]
    times, window = [], []
    for r in rows:
        start = r["switch_after"]
        samples = decisions[key(r)]
        times.extend(s["ns"] for s in samples)
        matched = [s["ns"] for s in samples if start < s["step"] <= start+20]
        assert len(matched) == 20
        window.extend(matched)
    times.sort()
    return dict(n=len(rows), completed=len(done), mean_steps=round(mean(done), 4) if done else "",
                median_steps=median(done) if done else "", min_steps=min(done, default=""),
                max_steps=max(done, default=""), decisions=len(times),
                mean_us=round(mean(times)/1000, 4), p95_us=times[ceil(.95*len(times))-1]/1000,
                p99_us=times[ceil(.99*len(times))-1]/1000, peak_us=times[-1]/1000,
                over250=sum(t > 250000 for t in times),
                over_pct=round(100*sum(t > 250000 for t in times)/len(times), 4),
                mean_total_ms=round(sum(times)/len(rows)/1e6, 5),
                window_us=round(mean(window)/1000, 4),
                window_over_pct=round(100*sum(t > 250000 for t in window)/len(window), 4))


def summarize(folder, repeats):
    runs, decisions = verify(folder, repeats)
    rows = []
    for case in ("all", *CASES):
        for method in METHODS:
            selected = [r for r in runs if r["method"] == method and case in ("all", r["case_id"])]
            rows.append(dict(case_id=case, method=method, **stats(selected, decisions)))
    with (folder/"summary.csv").open("w", newline="", encoding="utf-8") as f:
        writer = DictWriter(f, fieldnames=rows[0].keys(), lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)
    print(f"Verified {len(runs)} runs and {sum(map(len, decisions.values()))} routing decisions.")


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("请勿禁用复核断言")
    summarize(Path(sys.argv[1]), int(sys.argv[2]))
