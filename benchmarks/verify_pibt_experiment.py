import argparse
import csv
import math
import statistics
import sys
from collections import defaultdict
from itertools import combinations, groupby
from pathlib import Path

Point = tuple[int, int]
Positions = tuple[Point, ...]
Row = dict[str, str]
Case = tuple[str, str]


def snapshots(row: Row, count: int, suffix: str = "") -> Positions:
    return tuple((int(row[f"{name}{suffix}_x"]), int(row[f"{name}{suffix}_y"]))
                 for name in "abc"[:count])


def read_runs(path: Path):
    with path.open(newline="") as stream:
        rows = csv.DictReader(stream)
        for (router, scenario, _), group in groupby(rows, lambda row: (
                row["router"], row["scenario"], row["repeat"])):
            yield (router, scenario), list(group)


def separated(first: Point, second: Point) -> bool:
    return max(abs(first[0] - second[0]), abs(first[1] - second[1])) >= 2


def audit_step(case: Case, step: int, before: Positions, previous: Positions, after: Positions,
               floor: set[Point]) -> None:
    for current, next_point in zip(before, after):
        distance = sum(abs(first - second) for first, second in zip(current, next_point))
        if next_point not in floor or distance > 1:
            raise ValueError(f"{case}, step {step}: illegal move {current} to {next_point}")
    for i, j in combinations(range(len(after)), 2):
        a, b = after[i], after[j]
        checks = ((a, b), (a, before[j]), (b, before[i]), (a, previous[j]), (b, previous[i]))
        if not all(separated(first, second) for first, second in checks):
            raise ValueError(f"{case}, step {step}: spacing violation")


def audit(case: Case, rows: list[Row]) -> dict[str, str | int]:
    shared = case[1].startswith("three_")
    count = 3 if shared else 2
    main = 3 if shared else 2
    floor = {(x, main) for x in range(7)}
    floor |= {(4, 2), (4, 1), (5, 1), (6, 1)} if shared else {(4, 0), (4, 1)}
    start = ((2, main), (4, main), (4, 1))[:count]
    goal = ((6, main), (0, main), (4, 1))[:count]
    before = previous = snapshots(rows[0], count)
    if before != start:
        raise ValueError(f"{case}: unexpected starting positions")
    failures = []
    for step, row in enumerate(rows[1:], 1):
        if step != int(row["step"]):
            raise ValueError(f"{case}: missing step {step}")
        planned = snapshots(row, count, "_plan")
        actual = snapshots(row, count)
        audit_step(case, step, before, previous, planned, floor)
        audit_step(case, step, before, previous, actual, floor)
        if row["failed"] == "1":
            if (case[1] != "two_fault" or failures or before[1] != (4, 1) or
                    planned[1] != (4, 0) or actual != (planned[0], before[1])):
                raise ValueError(f"{case}: failure did not match the designated action")
            failures.append(step)
        elif actual != planned:
            raise ValueError(f"{case}: observed movement diverged")
        if case[1] == "three_fixed" and actual[2] != start[2]:
            raise ValueError(f"{case}: fixed C moved")
        previous, before = before, actual
    return {
        "router": case[0], "scenario": case[1], "complete": int(before == goal),
        "steps": len(rows) - 1, "spacing_violations": 0, "failure_step": failures[0] if failures else "",
        "inheritances": sum(int(row["inheritances"]) for row in rows) if case[0] != "v1.36" else "",
        "backtracks": sum(int(row["backtracks"]) for row in rows) if case[0] != "v1.36" else "",
        "pair_requests": sum(int(row.get("pair_requests", 0)) for row in rows),
        "parked_requests": sum(int(row.get("parked_requests", 0)) for row in rows),
        "search_pauses": sum(int(row.get("search_paused", 0)) for row in rows),
        "search_expansions": sum(int(row.get("expansions", 0)) for row in rows),
        "final": " ".join(f"({x},{y})" for x, y in before),
    }


def signature(rows: list[Row]):
    return [tuple(row[column] for column in (
        "step", "a_x", "a_y", "b_x", "b_y", "c_x", "c_y",
        "a_plan_x", "a_plan_y", "b_plan_x", "b_plan_y", "c_plan_x", "c_plan_y",
        "failed", "inheritances", "backtracks")) for row in rows]


def timing_columns(paths: list[Path], traces: dict[Case, list[Row]], budget_us: int):
    verified = {case: signature(rows) for case, rows in traces.items()}
    outcomes = {case: audit(case, rows)["complete"] for case, rows in traces.items()}
    samples = defaultdict(list)
    repeats = defaultdict(int)
    completions = defaultdict(list)
    search_samples = defaultdict(list)
    ordinary_samples = defaultdict(list)
    for path in paths:
        for case, rows in read_runs(path):
            if case[0] == "v1.38_cross_step":
                result = audit(case, rows)
                if result["complete"]:
                    completions[case].append(result["steps"])
                for row in rows[1:]:
                    samples_by_type = search_samples if row["cross_event"] in {
                        "found", "search_wait", "exhausted", "state_limit", "parked_request"
                    } else ordinary_samples
                    samples_by_type[case].append(int(row["decision_ns"]))
            elif signature(rows) != verified[case]:
                raise ValueError(f"{case}: repeated run differs from the verified trace")
            elif outcomes[case]:
                completions[case].append(len(rows) - 1)
            samples[case].extend(int(row["decision_ns"]) for row in rows[1:])
            repeats[case] += 1
    for case, measurements in samples.items():
        measurements.sort()
        over = sum(time > 1000 * budget_us for time in measurements)
        completed = completions[case]
        search = sorted(search_samples[case])
        ordinary = sorted(ordinary_samples[case])
        def segment_metrics(segment: list[int], name: str) -> dict:
            if not segment:
                return {f"{name}_{label}": "" for label in ("p95_us", "p99_us", "max_us", "over_pct")}
            return {
                f"{name}_p95_us": segment[math.ceil(0.95 * len(segment)) - 1] / 1000,
                f"{name}_p99_us": segment[math.ceil(0.99 * len(segment)) - 1] / 1000,
                f"{name}_max_us": max(segment) / 1000,
                f"{name}_over_pct": round(100 * sum(time > 1000 * budget_us for time in segment) /
                                           len(segment), 3),
            }
        yield case, {
            "repeats": repeats[case], "timed_steps": len(measurements), "budget_us": budget_us,
            "p95_us": measurements[math.ceil(0.95 * len(measurements)) - 1] / 1000,
            "p99_us": measurements[math.ceil(0.99 * len(measurements)) - 1] / 1000,
            "max_us": max(measurements) / 1000,
            "over_budget_steps": over, "over_budget_pct": round(100 * over / len(measurements), 3),
            "completed_runs": len(completed),
            "median_completed_steps": statistics.median(completed) if completed else "",
            "min_completed_steps": min(completed, default=""), "max_completed_steps": max(completed, default=""),
            **segment_metrics(search, "search"),
            **segment_metrics(ordinary, "ordinary"),
        }


def main() -> None:
    parser = argparse.ArgumentParser(description="Audit PIBT and v1.36 comparison traces")
    parser.add_argument("traces", type=Path, nargs="+")
    parser.add_argument("--timings", type=Path, nargs="+")
    parser.add_argument("--budget-us", type=int, default=250)
    args = parser.parse_args()
    traces = dict(run for path in args.traces for run in read_runs(path))
    summaries = {case: audit(case, rows) for case, rows in traces.items()}
    scenarios = {case[1] for case in traces}
    routers = {case[0] for case in traces}
    if len(summaries) != len(scenarios) * len(routers):
        raise ValueError("expected each router to use the same scenarios")
    if args.timings:
        metrics = dict(timing_columns(args.timings, traces, args.budget_us))
        for case, summary in summaries.items():
            summary.update(metrics[case])
    rows = list(summaries.values())
    writer = csv.DictWriter(sys.stdout, fieldnames=rows[0].keys(), lineterminator="\n")
    writer.writeheader()
    writer.writerows(rows)


if __name__ == "__main__":
    main()
