import argparse
import csv
import math
import statistics
import sys
from collections import defaultdict
from itertools import groupby
from pathlib import Path

from verify_shared_bay import GOAL, START, Positions, check_route, search

Row = dict[str, str]


def positions(row: Row, suffix: str = "") -> Positions:
    return tuple((int(row[f"{name}{suffix}_x"]), int(row[f"{name}{suffix}_y"]))
                 for name in "abc")


def runs(path: Path):
    with path.open(newline="") as stream:
        rows = csv.DictReader(stream)
        for (_, scenario), group in groupby(rows, lambda row: (row["repeat"], row["scenario"])):
            yield scenario, list(group)


def audit(scenario: str, rows: list[Row]) -> dict[str, int | str]:
    route = [positions(row) for row in rows]
    check_route(route)
    if [int(row["step"]) for row in rows] != list(range(len(rows))):
        raise ValueError(f"{scenario}: steps are incomplete")
    failures = 0
    for step, row in enumerate(rows[1:], 1):
        planned = positions(row, "_plan")
        # Audit the issued command from the actual history, independently of feedback.
        check_route([*route[:step], planned])
        if row["failed"] == "1":
            failures += 1
            if route[step] != (planned[0], planned[1], route[step - 1][2]):
                raise ValueError(f"{scenario}, step {step}: unexpected failure feedback")
        elif route[step] != planned:
            raise ValueError(f"{scenario}, step {step}: execution diverged without failure")
    if failures != int(scenario == "return_fault"):
        raise ValueError(f"{scenario}: unexpected number of injected failures")

    calls = [row for row in rows if row["outcome"]]
    if scenario == "fixed":
        if route[-1] == GOAL or calls or any(state[2] != START[2] for state in route):
            raise ValueError("the fixed control unexpectedly moved C or ran a yield search")
    elif route[-1] != GOAL or not calls or not any(state[2] != START[2] for state in route):
        raise ValueError(f"{scenario}: the parked droplet did not yield and return")
    for row in calls:
        if row["parked"] != "3" or row["blocked"] not in {"1", "2"}:
            raise ValueError(f"{scenario}: unexpected participant in the local search")
    return {
        "scenario": scenario, "steps": len(rows) - 1, "complete": int(route[-1] == GOAL),
        "spacing_violations": 0, "search_calls": len(calls),
        "first_search_step": calls[0]["step"] if calls else "",
        "first_search_states": calls[0]["states"] if calls else "",
        "failures": failures,
    }


def signature(rows: list[Row]):
    return [(positions(row), positions(row, "_plan"), row["outcome"], row["states"], row["failed"])
            for row in rows]


def percentile(samples: list[int], fraction: float) -> float | str:
    if not samples:
        return ""
    index = math.ceil(fraction * len(samples)) - 1
    return round(sorted(samples)[index] / 1000, 3)


def timing_rows(path: Path, traces: dict[str, list[Row]], budget_us: int) -> list[dict]:
    decisions = defaultdict(list)
    searches = defaultdict(list)
    counts = defaultdict(int)
    for scenario, rows in runs(path):
        if signature(rows) != signature(traces[scenario]):
            raise ValueError(f"{scenario}: timing run diverged from audited trace")
        counts[scenario] += 1
        decisions[scenario].extend(int(row["decision_ns"]) for row in rows[1:])
        searches[scenario].extend(int(row["search_ns"]) for row in rows if row["outcome"])
    results = []
    for scenario, samples in decisions.items():
        search_ns = searches[scenario]
        over = sum(time > 1000 * budget_us for time in samples)
        results.append({
            "scenario": scenario, "timing_runs": counts[scenario], "timed_steps": len(samples),
            "budget_us": budget_us, "over_budget_steps": over,
            "over_budget_pct": round(100 * over / len(samples), 3),
            "decision_p95_us": percentile(samples, 0.95),
            "decision_p99_us": percentile(samples, 0.99),
            "decision_max_us": percentile(samples, 1),
            "median_search_us": statistics.median(search_ns) / 1000 if search_ns else "",
            "p95_search_us": percentile(search_ns, 0.95),
        })
    return results


def main() -> None:
    parser = argparse.ArgumentParser(description="Audit the automatic parked-droplet yield")
    parser.add_argument("trace", type=Path)
    parser.add_argument("--timings", type=Path)
    parser.add_argument("--budget-us", type=int, default=250)
    args = parser.parse_args()
    traces = dict(runs(args.trace))
    summaries = [audit(scenario, rows) for scenario, rows in traces.items()]
    fixed_oracle, _ = search(c_fixed=True)
    movable_oracle, _ = search(c_fixed=False)
    if fixed_oracle or not movable_oracle:
        raise ValueError("independent v1.35 reference failed")
    if args.timings:
        stats = {row["scenario"]: row for row in timing_rows(args.timings, traces, args.budget_us)}
        summaries = [{**row, **stats[row["scenario"]]} for row in summaries if row["scenario"] in stats]
    writer = csv.DictWriter(sys.stdout, fieldnames=summaries[0].keys(), lineterminator="\n")
    writer.writeheader()
    writer.writerows(summaries)


if __name__ == "__main__":
    main()
