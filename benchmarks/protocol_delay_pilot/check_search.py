"""Validate matched starts, both clearance histories, path length, and timing denominators."""
import csv
import itertools
import math
import sys
from collections import defaultdict
from functools import lru_cache
from pathlib import Path

from solve_case46 import choices, point, separate, solve

GOALS = ((51, 4), (53, 4))
METHODS = ("bfs", "astar", "sliced")


def read(path):
    with path.open(newline="", encoding="utf-8") as source:
        return list(csv.DictReader(source))


def key(row):
    return row["fault"], row["policy"], int(row["repeat"]), row["method"]


@lru_cache(None)
def shortest(start):
    path, expanded = solve(start, GOALS, {3: set(), 4: set()})
    print("independent search", start, "minimum", len(path)-1, "expanded", expanded)
    return len(path)-1


def check_run(row, ticks):
    origin = state = tuple(point(ticks[0][k]) for k in ("a", "b", "old_a", "old_b"))
    path, times = [], []
    expanded = 0
    for i, tick in enumerate(ticks):
        a, b, old_a, old_b = state
        assert state == tuple(point(tick[k]) for k in ("a", "b", "old_a", "old_b"))
        x, y = point(tick["next_a"]), point(tick["next_b"])
        assert x in choices(a, GOALS[0], set()) and y in choices(b, GOALS[1], set())
        assert all(separate(p, q) for p, q in ((x, y), (x, b), (y, a), (x, old_b), (y, old_a)))
        assert int(tick["tick"]) == int(row["first_search"]) + i
        state = x, y, a, b
        if tick["searched"] == "1":
            times.append(int(tick["ns"]))
        if row["method"] == "sliced":
            assert 0 <= int(tick["expanded"]) - expanded <= 64
        expanded = int(tick["expanded"])
        if i < int(row["waits"]):
            assert (x, y) == (a, b)
        else:
            path.append((x, y))
    assert len(times) == int(row["search_calls"]) and sum(times) == int(row["search_ns"])
    assert sum(t > 250000 for t in times) == int(row["search_over250"])
    assert expanded == int(row["expanded"])
    if int(row["finish"]) > 0:
        assert path[-1] == GOALS and int(row["mix"]) == int(ticks[-1]["tick"])
        assert len(path) == int(row["length"]) == shortest(origin)
    return origin, path, times


def summarize(rows, times):
    def total(k):
        return sum(int(r[k]) for r in rows)

    calls = total("decisions")
    ordered = sorted(times)
    return [len(rows), sum(int(r["finish"]) > 0 for r in rows), calls,
            round(total("total_ns")/calls/1000, 3), total("over250"), round(100*total("over250")/calls, 4),
            len(times), round(sum(times)/len(times)/1000, 3),
            ordered[math.ceil(.95*len(times))-1]/1000, ordered[-1]/1000,
            total("search_over250"), round(100*total("search_over250")/len(times), 4),
            round(sum(times)/len(rows)/1000, 3)]


def main(folder):
    if not __debug__:
        raise RuntimeError("Run without -O to enable the checks")
    rows = read(folder/"runs.csv")
    ticks = defaultdict(list)
    for t in read(folder/"ticks.csv"):
        ticks[key(t)].append(t)
    runs = {key(r): r for r in rows}
    repeats = max(k[2] for k in runs) + 1
    cases = list(itertools.product(("46", "3"), ("replan", "retry"), range(repeats)))
    assert len(rows) == len(runs) == len(cases)*3 and runs.keys() == ticks.keys()
    timings = {}
    for case in cases:
        starts, paths = {}, {}
        for method in METHODS:
            k = (*case, method)
            starts[method], paths[method], timings[k] = check_run(runs[k], ticks[k])
        assert len(set(starts.values())) == 1
        assert paths["astar"] == paths["sliced"]
    with (folder/"summary.csv").open("w", newline="", encoding="utf-8") as out:
        writer = csv.writer(out)
        writer.writerow("fault method trials completed calls mean_us over250 over_pct search_calls "
                        "search_mean_us search_p95_us search_max_us search_over250 search_over_pct "
                        "mean_sum_search_us".split())
        for fault in ("46", "3", "both"):
            for method in METHODS:
                keys = [k for k in runs if k[3] == method and fault in (k[0], "both")]
                group = [runs[k] for k in keys]
                times = [t for k in keys for t in timings[k]]
                writer.writerow([fault, method, *summarize(group, times)])
    print("Verified", len(rows), "runs")


if __name__ == "__main__":
    main(Path(sys.argv[1]))
