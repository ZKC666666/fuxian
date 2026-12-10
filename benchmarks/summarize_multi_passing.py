import argparse
import csv
import math
import statistics
from collections import defaultdict
from dataclasses import dataclass, field
from pathlib import Path

MODES = ("baseline", "early", "early_retry")
CaseKey = tuple[str, int, str]


@dataclass(frozen=True)
class Outcome:
    droplets: int
    steps: int
    arrived: int
    fault_step: int
    cleared_step: int

    @property
    def completed(self) -> bool:
        return self.arrived == self.droplets


@dataclass
class Case:
    outcome: Outcome
    decisions: list[int] = field(default_factory=list)
    search_decisions: list[int] = field(default_factory=list)
    timings: int = 0


def load_cases(paths: list[Path]) -> dict[CaseKey, Case]:
    cases = {}
    for path in paths:
        with path.open(newline="") as stream:
            for row in csv.DictReader(stream):
                key = row["case"], int(row["seed"]), row["mode"]
                outcome = Outcome(*(int(row[name]) for name in (
                    "droplets", "steps", "arrived", "fault_step", "cleared_step")))
                case = cases.setdefault(key, Case(outcome))
                decisions = [int(value) for value in row["decision_ns"].split(";")]
                searches = [int(value) for value in row["searches_at_step"].split(";")]
                if (case.outcome != outcome or row["spacing_violations"] != "0" or
                        len(decisions) != outcome.steps or len(searches) != outcome.steps):
                    raise ValueError(f"{path}: inconsistent or unsafe result for {key}")
                case.decisions.extend(decisions)
                case.search_decisions.extend(value for value, count in zip(decisions, searches) if count)
                case.timings += 1
    for name, seed, _ in cases:
        if any((name, seed, mode) not in cases for mode in MODES):
            raise ValueError(f"{name}, {seed}: incomplete comparison")
    return cases


def percentile(sorted_samples: list[int], fraction: float) -> float | str:
    if not sorted_samples:
        return ""
    index = math.ceil(len(sorted_samples) * fraction) - 1
    return round(sorted_samples[index] / 1000, 3)


def summarize_rows(cases: dict[CaseKey, Case], budget_us: int) -> list[dict]:
    groups = defaultdict(list)
    for key, case in cases.items():
        name, _, mode = key
        groups[case.outcome.droplets, "all", mode].append(key)
        parts = name.split("_")
        scope = "_".join(part for part in parts if not part.isdecimal())
        groups[case.outcome.droplets, scope, mode].append(key)

    summaries = []
    for (droplets, scope, mode), keys in sorted(
            groups.items(), key=lambda item: (*item[0][:2], MODES.index(item[0][2]))):
        complete_steps = []
        saved_steps = []
        decision_ns = []
        search_ns = []
        arrivals = 0
        faults = 0
        fault_to_clear = []
        for key in keys:
            case = cases[key]
            outcome = case.outcome
            baseline = cases[key[0], key[1], "baseline"].outcome
            arrivals += outcome.arrived
            faults += int(outcome.fault_step > 0)
            decision_ns.extend(case.decisions)
            search_ns.extend(case.search_decisions)
            if outcome.fault_step > 0 and outcome.cleared_step > outcome.fault_step:
                fault_to_clear.append(outcome.cleared_step - outcome.fault_step)
            if outcome.completed:
                complete_steps.append(outcome.steps)
                if baseline.completed and (not key[0].endswith("_fault") or
                                           baseline.fault_step > 0 and outcome.fault_step > 0):
                    saved_steps.append(baseline.steps - outcome.steps)
        decision_ns.sort()
        search_ns.sort()
        over = sum(time > 1000 * budget_us for time in decision_ns)
        summaries.append({
            "droplets": droplets, "scope": scope, "mode": mode,
            "cases": len(keys), "completed_cases": len(complete_steps),
            "completed_pct": round(100 * len(complete_steps) / len(keys), 3),
            "arrivals": arrivals, "tasks": len(keys) * droplets,
            "median_steps_completed": statistics.median(complete_steps) if complete_steps else "",
            "matched_baseline_cases": len(saved_steps),
            "median_saved_steps": statistics.median(saved_steps) if saved_steps else "",
            "min_saved_steps": min(saved_steps, default=""),
            "max_saved_steps": max(saved_steps, default=""),
            "fault_triggered_cases": faults,
            "median_fault_to_clear_steps": statistics.median(fault_to_clear) if fault_to_clear else "",
            "timed_steps": len(decision_ns), "budget_us": budget_us,
            "p50_us": percentile(decision_ns, 0.50), "p95_us": percentile(decision_ns, 0.95),
            "p99_us": percentile(decision_ns, 0.99), "max_us": percentile(decision_ns, 1),
            "over_budget_steps": over, "over_budget_pct": round(100 * over / len(decision_ns), 4),
            "search_steps": len(search_ns), "search_step_p95_us": percentile(search_ns, 0.95),
        })
    return summaries


def case_rows(cases: dict[CaseKey, Case]) -> list[dict]:
    rows = []
    for (name, seed, mode), case in sorted(cases.items()):
        outcome = case.outcome
        rows.append({
            "case": name, "seed": seed, "mode": mode, "droplets": outcome.droplets,
            "steps": outcome.steps, "arrived": outcome.arrived, "completed": int(outcome.completed),
            "fault_step": outcome.fault_step, "cleared_step": outcome.cleared_step,
            "spacing_violations": 0, "timing_runs": case.timings,
        })
    return rows


def write_table(path: Path, rows: list[dict]) -> None:
    with path.open("w", newline="", encoding="utf-8") as stream:
        writer = csv.DictWriter(stream, fieldnames=rows[0].keys(), lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)


def main() -> None:
    parser = argparse.ArgumentParser(description="Summarize paired multi-droplet experiments")
    parser.add_argument("--budget-us", type=int, default=250)
    parser.add_argument("summary", type=Path)
    parser.add_argument("outcomes", type=Path)
    parser.add_argument("raw", type=Path, nargs="+")
    args = parser.parse_args()
    cases = load_cases(args.raw)
    write_table(args.summary, summarize_rows(cases, args.budget_us))
    write_table(args.outcomes, case_rows(cases))


if __name__ == "__main__":
    main()
