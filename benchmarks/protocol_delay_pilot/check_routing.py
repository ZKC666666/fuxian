"""Audit fault matching, handoff prefixes and timing denominators."""
import csv
import sys
from collections import defaultdict
from pathlib import Path
from statistics import median
from check_protocol import read, key, FAULTS


def check_trace(folder, diagnostics):
    prefixes = defaultdict(list)
    faults = defaultdict(list)
    for r in read(folder / "moves.csv"):
        if r["fault"] == "0":
            continue
        k = key(r)
        step, x, y, px, py, ax, ay = map(int, (r[f] for f in
            "step x y plan_x plan_y actual_x actual_y".split()))
        if step <= 132:
            prefixes[k].append((step, r["id"], x, y, px, py, ax, ay, r["goal_x"], r["goal_y"], r["module"]))
        if (px, py) != (ax, ay):
            assert (x, y) == (ax, ay) and r["id"] == k[3]
            faults[k].append((step, x, y, px, py))
    for k, row in diagnostics.items():
        if k[3] == "0" or row["status"] == "unmatched":
            continue
        assert faults[k] == [FAULTS[k[3]]]
        if k[-1].startswith(("handoff", "late_")):
            end = 132 if k[-1].startswith("late_") else FAULTS[k[3]][0]
            def through(method):
                return [x for x in prefixes[(*k[:-1], method)] if x[0] <= end]
            assert through(k[-1]) == through("cost")
    bay = list(read(folder/"bay.csv"))
    assert any(r["method"] == "cross" and int(r["requests"]) for r in bay)
    assert any(r["method"] == "cross" and r["complete"] == "1" for r in bay)


def summarize(group):
    def total(field):
        return sum(int(r[field]) for r in group)
    done = [int(r["finish"]) for r in group if r["status"] == "done"]
    calls = total("decisions")
    recovery = total("recovery_calls")
    return [len(group), len(done), sum(done), min(done, default=""), median(done) if done else "",
            max(done, default=""), calls, round(total("ns")/calls/1000, 3),
            round(100*total("over250")/calls, 4), max(int(r["peak_ns"]) for r in group)/1000,
            total("solo_searches"), total("pair_requests"), total("found"), recovery,
            round(total("recovery_ns")/recovery/1000, 3) if recovery else "", total("recovery_over")]


def main(folder):
    if not __debug__:
        raise RuntimeError("run with assertions enabled")
    diagnostics, runs = {}, defaultdict(list)
    for row in read(folder/"runs.csv"):
        assert None not in row and row["arrival4"] is not None
        k = key(row)
        if row["rep"] == "-1":
            diagnostics[k] = row
        else:
            runs[k].append(row)
    assert diagnostics.keys() == runs.keys() and len(runs) == 68
    repeats = len(next(iter(runs.values())))
    grouped = defaultdict(list)
    for k, trials in runs.items():
        assert sorted(int(r["rep"]) for r in trials) == list(range(repeats))
        for r in trials:
            if r["status"] == "unmatched":
                assert k[3] == "46" and k[4] in ("basic", "solo", "cross")
                continue
            assert int(r["injected"]) == (k[3] != "0")
            if r["status"] == "done":
                assert int(r["arrivals"]) == 4*int(r["groups"]) and not r["remaining"]
            if k[3] == "0":
                grouped["normal", k[4]].append(r)
                assert r["finish"] == diagnostics[k]["finish"]
            else:
                grouped[k[3], k[4]].append(r)
    check_trace(folder, diagnostics)
    with (folder/"summary.csv").open("w", newline="", encoding="utf-8") as out:
        writer = csv.writer(out)
        writer.writerow("scope method runs done completed_steps min_finish median_finish max_finish "
                        "calls mean_us over_pct peak_us solo_searches pair_requests found "
                        "recovery_calls recovery_mean_us recovery_over".split())
        for name, group in sorted(grouped.items()):
            row = [*name, *summarize(group)]
            writer.writerow(row)
            print(row)
    print("Matched trace prefixes; repetitions per configuration:", repeats)


if __name__ == "__main__":
    main(Path(sys.argv[1]))
