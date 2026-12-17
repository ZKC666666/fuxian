"""Check participation, exact fault matching and the measured stationary-partner trap."""
import csv
import sys
from collections import defaultdict
from pathlib import Path

from solve_case46 import solve, point

METHODS = ("cost", "legacy", "basic")
FAULTS = {"46": (8, 52, 2, 52, 1), "3": (9, 55, 3, 54, 3)}


def read(path):
    with path.open(encoding="utf-8", newline="") as source:
        yield from csv.DictReader(source)


def key(row):
    return tuple(row[k] for k in ("groups", "pct", "seed", "fault", "method"))


def verify_moves(folder, reference):
    prefixes = defaultdict(list)
    failures = defaultdict(list)
    held = []
    for r in read(folder/"moves.csv"):
        fault = r["fault"]
        if fault == "0":
            continue
        step, x, y, px, py, ax, ay = (int(r[k]) for k in
                                     "step x y plan_x plan_y actual_x actual_y".split())
        if step <= FAULTS[fault][0]:
            prefixes[key(r)].append((step, r["id"], x, y, px, py, ax, ay))
        if (px, py) != (ax, ay):
            assert (x, y) == (ax, ay) and r["id"] == fault
            failures[key(r)].append((step, x, y, px, py))
        if fault == "3" and r["method"] == "basic" and r["id"] == "3" and step >= 11:
            assert (x, y, ax, ay) == (55, 4, 55, 4)
            held.append(step)
    assert held == list(range(11, 2001))
    for k, row in reference.items():
        if k[3] == "0" or row["status"] == "unmatched":
            continue
        assert failures[k] == [FAULTS[k[3]]]
        if k[-1] == "handoff":
            assert prefixes[k] == prefixes[(*k[:-1], "cost")]


def verify_detour(folder):
    samples = [r for r in read(folder/"candidates.csv") if r["method"] == "basic" and r["fault"] == "3"]
    row = samples[0]
    assert (row["drops"], row["active"], row["reserved"]) == ("2", "0", "1")
    start = tuple(point(row[k]) for k in ("a", "b", "old_a", "old_b"))
    path, _ = solve(start, (point(row["goal"]), start[1]), {3: set(), 4: set()})
    assert all(s[1] == start[1] for s in path)
    with (folder/"detour.csv").open("w", newline="", encoding="utf-8") as out:
        writer = csv.writer(out)
        writer.writerow(["local_step", "x3", "y3", "x4", "y4"])
        for i, (a, b, _, _) in enumerate(path):
            writer.writerow([i, *a, *b])
    print("Fixed partner minimum:", len(path)-1)


def main(folder):
    if not __debug__:
        raise RuntimeError("Run without -O")
    reference = {}
    measured = defaultdict(list)
    for r in read(folder/"runs.csv"):
        assert None not in r and r["remaining"] is not None
        if int(r["rep"]) < 0:
            reference[key(r)] = r
        else:
            measured[key(r)].append(r)
    assert len(reference) == len(measured) == 44
    repeats = len(next(iter(measured.values())))
    for k, group in measured.items():
        assert sorted(int(r["rep"]) for r in group) == list(range(repeats))
        for r in group:
            for name in "status finish arrivals pending last_move moved pibt reserved shared special injected remaining".split():
                assert r[name] == reference[k][name]
            if r["status"] == "unmatched":
                assert k[-2:] == ("46", "basic")
                continue
            assert int(r["injected"]) == int(k[3] != "0")
            if r["status"] == "done":
                assert int(r["arrivals"]) == 4*int(r["groups"]) and not r["remaining"]
    verify_moves(folder, reference)
    verify_detour(folder)
    with (folder/"summary.csv").open("w", newline="", encoding="utf-8") as out:
        writer = csv.writer(out)
        writer.writerow("scope method cases done sum_finish decisions pibt pibt_pct reserved shared special "
                        "inheritances backtracks mean_us over_pct peak_us".split())
        for n in ("9", "15", "25", "all"):
            for m in METHODS:
                cases = [k for k in measured if k[3] == "0" and k[4] == m and n in (k[0], "all")]
                values = [r for k in cases for r in measured[k]]
                done = [int(reference[k]["finish"]) for k in cases if reference[k]["status"] == "done"]
                def total(column):
                    return sum(int(r[column]) for r in values)
                calls = total("decisions")
                result = [n,m,len(cases),len(done),sum(done),calls,total("pibt"),round(100*total("pibt")/calls,3),
                          *(total(f) for f in ("reserved","shared","special","inheritances","backtracks")),
                          round(total("ns")/calls/1000,3), round(100*total("over250")/calls,4),
                          max(int(r["peak_ns"]) for r in values)/1000]
                writer.writerow(result)
                if n == "all":
                    print(result)


if __name__ == "__main__":
    main(Path(sys.argv[1]))
