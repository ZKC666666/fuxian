"""Run the fixed Table I cases and export paired results and group timelines."""

import argparse
import csv
import subprocess
from collections import defaultdict
from pathlib import Path
from statistics import mean
from tempfile import TemporaryDirectory


MODES = ("immediate", "after_batch", "batch_plan")
TIMING_COLUMNS = {"plan_step_total_us", "loop_total_us", "batch_planning_us", "replay_us"}


def read_rows(path):
    with path.open(encoding="utf-8", newline="") as stream:
        return list(csv.DictReader(stream))


def write_rows(path, rows):
    with path.open("w", encoding="utf-8", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=list(rows[0]), lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)


def summarize(trials):
    inputs = defaultdict(dict)
    for row in trials:
        key = (row["groups"], row["scenario"], row["output_probability"], row["seed"])
        modes = inputs[key]
        if row["mode"] in modes:
            raise ValueError(f"Repeated mode for input {key}")
        modes[row["mode"]] = row

    scenarios = defaultdict(list)
    for key, modes in inputs.items():
        if set(modes) != set(MODES) or len({r["outcome_pattern"] for r in modes.values()}) != 1:
            raise ValueError(f"Modes did not receive the same input {key}")
        scenarios[key[:3]].append(modes)

    result = []
    for (groups, scenario, probability), cases in scenarios.items():
        complete = {mode: sum(case[mode]["status"] == "complete" for case in cases)
                    for mode in MODES}
        paired = [case for case in cases
                  if all(case[mode]["status"] == "complete" for mode in MODES)]
        steps = {mode: [int(case[mode]["steps"]) for case in paired] for mode in MODES}
        savings = [batch - immediate
                   for batch, immediate in zip(steps["batch_plan"], steps["immediate"])]
        savings_fraction = [saved / batch for saved, batch in zip(savings, steps["batch_plan"])]
        result.append({
            "groups": groups,
            "scenario": scenario,
            "output_probability": probability,
            "inputs": len(cases),
            "immediate_complete": complete["immediate"],
            "after_batch_complete": complete["after_batch"],
            "batch_plan_complete": complete["batch_plan"],
            "complete_pairs": len(paired),
            "immediate_mean_steps": f"{mean(steps['immediate']):.2f}" if paired else "",
            "after_batch_mean_steps": f"{mean(steps['after_batch']):.2f}" if paired else "",
            "batch_plan_mean_steps": f"{mean(steps['batch_plan']):.2f}" if paired else "",
            "mean_saved_steps": f"{mean(savings):.2f}" if paired else "",
            "mean_saved_percent": f"{100 * mean(savings_fraction):.2f}" if paired else "",
            "immediate_faster": sum(saved > 0 for saved in savings),
            "same_steps": sum(saved == 0 for saved in savings),
            "batch_plan_faster": sum(saved < 0 for saved in savings),
        })
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("output_directory", type=Path)
    args = parser.parse_args()
    exe = args.executable.resolve()
    trials = []
    timelines = []

    with TemporaryDirectory() as work:
        for groups in (9, 15, 25):
            path = Path(work) / f"table_i_{groups}.csv"
            run = subprocess.run(
                [str(exe), "--groups", str(groups), "--batch-baseline", str(path), "--group-timeline"],
                cwd=work, check=False,
            )
            if run.returncode not in (0, 1):
                raise RuntimeError(f"Experiment command failed for {groups} groups")
            rows = read_rows(path)
            groups_rows = read_rows(path.with_name(path.name + ".groups.csv"))
            if len(rows) != 60 or len(groups_rows) != 60 * groups:
                raise ValueError(f"Incomplete CSV output for {groups} groups")
            trials.extend(rows)
            timelines.extend(groups_rows)

    output = args.output_directory
    output.mkdir(parents=True, exist_ok=True)
    write_rows(output / "trials.csv", trials)
    write_rows(output / "group_timelines.csv", timelines)
    write_rows(output / "paired_summary.csv", summarize(trials))

    reference = read_rows(Path(__file__).parent / "table_i_v1_15/trials.csv")
    def strip_time(row):
        return {key: value for key, value in row.items() if key not in TIMING_COLUMNS}

    if list(map(strip_time, trials)) != list(map(strip_time, reference)):
        raise SystemExit("Recorded results differ from v1.15 outside timing columns. See the saved CSV files.")
    print(f"{len(trials)} trials match v1.15 outside timing columns. Saved {len(timelines)} group timelines.")


if __name__ == "__main__":
    main()
