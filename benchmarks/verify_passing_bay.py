import argparse
import csv
import math
import statistics
from itertools import groupby
from pathlib import Path

Point = tuple[int, int]
Positions = tuple[Point, Point]
Row = dict[str, str]
Case = tuple[str, str]
START: Positions = ((2, 2), (4, 2))
GOAL: Positions = ((6, 2), (0, 2))
BAY_ENTRANCE = (4, 1)
BAY_END = (4, 0)
OPEN = {(x, 2) for x in range(7)} | {BAY_ENTRANCE, BAY_END}


def positions(row: Row, planned: bool = False) -> Positions:
    suffix = "_plan" if planned else ""
    return ((int(row[f"a{suffix}_x"]), int(row[f"a{suffix}_y"])),
            (int(row[f"b{suffix}_x"]), int(row[f"b{suffix}_y"])))


def read_runs(path: Path):
    with path.open(newline="") as stream:
        rows = csv.DictReader(stream)
        for (_, mode, scenario), run in groupby(rows, lambda row: (
                row["repeat"], row["mode"], row["scenario"])):
            yield (mode, scenario), list(run)


def audit_step(before: Positions, previous: Positions, after: Positions) -> None:
    for current, goal, next_point in zip(before, GOAL, after):
        distance = sum(abs(first - second) for first, second in zip(current, next_point))
        if next_point not in OPEN or distance > 1 or (current == goal and distance != 0):
            raise ValueError(f"invalid movement {current} to {next_point}")
    a, b = after
    cross_checks = [(a, b), (a, before[1]), (b, before[0]), (a, previous[1]), (b, previous[0])]
    for first, second in cross_checks:
        if max(abs(x - y) for x, y in zip(first, second)) < 2:
            raise ValueError(f"spacing violation {first} and {second}")


def audit_trace(case: Case, rows: list[Row]) -> dict[str, int | str]:
    if positions(rows[0]) != START or positions(rows[-1]) != GOAL:
        raise ValueError(f"{case}: missing start or final arrivals")
    current = previous = START
    failures = []
    first_depth = None
    for step, row in enumerate(rows[1:], 1):
        if step != int(row["step"]):
            raise ValueError(f"{case}: missing or unordered step {step}")
        planned, actual = positions(row, planned=True), positions(row)
        try:
            audit_step(current, previous, planned)
            audit_step(current, previous, actual)
        except ValueError as error:
            raise ValueError(f"{case}, step {step}: {error}") from error
        if row["failed_move"] == "1":
            if failures or current[1] != BAY_ENTRANCE or planned[1] != BAY_END or (
                    actual != (planned[0], current[1])):
                raise ValueError(f"{case}, step {step}: failure did not match the designated action")
            failures.append(step)
        elif actual != planned:
            raise ValueError(f"{case}, step {step}: movement changed without a failure")
        if actual[1] == BAY_END and first_depth is None:
            first_depth = step
        previous, current = current, actual
    if len(failures) != int(case[1] == "failed_entry") or first_depth is None:
        raise ValueError(f"{case}: expected the named failure and a confirmed yield")
    first_pair_step = next(int(row["step"]) for row in rows if row["action"] == "pair_recovery")
    if failures and failures[0] >= first_depth:
        raise ValueError(f"{case}: failure did not occur on the first attempt")
    return {
        "mode": case[0], "scenario": case[1], "steps": len(rows) - 1, "arrived": 2,
        "spacing_violations": 0, "first_pair_step": first_pair_step,
        "failed_step": failures[0] if failures else "",
        "first_yield_clear_step": first_depth,
        "failure_to_clear_steps": first_depth - failures[0] if failures else "",
        "searches": int(rows[-1]["detour_searches"]),
        "retries": sum(row["action"] == "pair_retry" for row in rows),
    }


def signature(rows: list[Row]):
    return [(positions(row), positions(row, planned=True), row["failed_move"],
             row["detour_searches"], row["pair_recovery_failures"]) for row in rows]


def timing_columns(original: list[Path], variants: list[Path], traces: dict[Case, list[Row]]):
    signatures = {case: signature(rows) for case, rows in traces.items()}
    first_pair_steps = {
        case: next(int(row["step"]) for row in rows if row["action"] == "pair_recovery")
        for case, rows in traces.items()
    }
    samples = {case: ([], [], []) for case in traces}
    for path in original + variants:
        for case, rows in read_runs(path):
            if signature(rows) != signatures[case]:
                raise ValueError(f"{path}, {case}: timing run diverged from verified trace")
            if path in variants and case[0] == "baseline":
                continue
            totals, planning, first_search = samples[case]
            steps = rows[1:]
            planning.extend(int(row["decision_ns"]) for row in steps)
            totals.append(sum(int(row["decision_ns"]) + int(row["feedback_ns"]) for row in steps))
            first_search.append(int(rows[first_pair_steps[case]]["decision_ns"]))
    for case, (totals, planning, first_search) in samples.items():
        if not totals:
            raise ValueError(f"{case}: missing timing runs")
        sorted_planning = sorted(planning)
        p95 = sorted_planning[math.ceil(0.95 * len(sorted_planning)) - 1]
        yield case, {
            "timing_runs": len(totals),
            "median_router_total_us": statistics.median(totals) / 1000,
            "p95_plan_step_us": p95 / 1000,
            "median_first_pair_step_us": statistics.median(first_search) / 1000,
        }


def main() -> None:
    parser = argparse.ArgumentParser(description="Check passing-bay traces and summarize Release timings")
    parser.add_argument("original_trace", type=Path)
    parser.add_argument("variant_trace", type=Path)
    parser.add_argument("--original-timings", type=Path, nargs="*", default=[])
    parser.add_argument("--variant-timings", type=Path, nargs="*", default=[])
    arguments = parser.parse_args()
    original = dict(read_runs(arguments.original_trace))
    variants = dict(read_runs(arguments.variant_trace))
    for case, rows in original.items():
        if signature(rows) != signature(variants[case]):
            raise ValueError(f"{case}: baseline mode differs from the original release")
    traces = {**variants, **original}
    if len(traces) != 6:
        raise ValueError("expected three modes with two scenarios each")
    summaries = {case: audit_trace(case, rows) for case, rows in traces.items()}
    if arguments.original_timings or arguments.variant_timings:
        for case, metrics in timing_columns(arguments.original_timings, arguments.variant_timings, traces):
            summaries[case].update(metrics)
    rows = list(summaries.values())
    with open(1, "w", newline="", encoding="utf-8", closefd=False) as stdout:
        writer = csv.DictWriter(stdout, fieldnames=rows[0].keys(), lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)


if __name__ == "__main__":
    main()
