"""用 v1.30 保存的分支序列对照两种液滴大小。"""

import argparse
import csv
from pathlib import Path
from shutil import copyfile
from statistics import mean
import sys
from tempfile import TemporaryDirectory


BASELINE = Path(__file__).resolve().parent.with_name("table_iv_v1_30")
sys.path.insert(0, str(BASELINE))
from run_scenarios import PAPER as PAPER_2X2, require, run_case, write_csv


PAPER_3X3 = (310.80, 331.20, 336.00, 353.40)
METRICS = ("steps", "last_detect", "last_removed", "steps_after_last_detect", "mean_loop_ms")


def read_cases():
    with (BASELINE / "results" / "trials.csv").open(encoding="utf-8", newline="") as stream:
        cases = list(csv.DictReader(stream))
    expected = {(scenario, 1400 + 100 * (scenario - 1) + repeat)
                for scenario in range(1, 5) for repeat in range(5)}
    observed = {(int(case["scenario"]), int(case["seed"])) for case in cases}
    require(len(cases) == len(expected) and observed == expected, "unexpected v1.30 seed list")
    for case in cases:
        require(int(case["output_percent"]) == PAPER_2X2[int(case["scenario"]) - 1][0]
                and len(case["pattern"]) == 9 and set(case["pattern"]) <= {"O", "W"}
                and case["status"] == "complete", "invalid archived trial input")
    return cases


def compare_case(exe, directory, scratch, case):
    scenario, probability, seed = (int(case[key]) for key in ("scenario", "output_percent", "seed"))
    arguments = (scenario, probability, seed)
    pattern = case["pattern"]
    small = run_case(exe, scratch, *arguments, fixed_pattern=pattern)
    large = run_case(exe, directory, *arguments, droplet_side=3, fixed_pattern=pattern)
    small_trace = scratch / small["trace"]
    replay_matches = (small["status"] == "complete" and small["steps"] == case["steps"]
                      and small_trace.read_text(encoding="utf-8") ==
                      (BASELINE / "results" / case["trace"]).read_text(encoding="utf-8"))
    if not replay_matches:
        if small["trace"]:
            retained = directory / "baseline_mismatches" / Path(small["trace"]).name
            retained.parent.mkdir(exist_ok=True)
            copyfile(small_trace, retained)
        small.update(status="validation_failed",
                     error=small["error"] or "2×2 replay differs from the archived trace")
    comparable = small["status"] == large["status"] == "complete"
    pair = dict(scenario=scenario, output_percent=probability, seed=seed, pattern=pattern,
                status_2x2=small["status"], status_3x3=large["status"],
                output_arrivals_3x3=large["output_arrivals"], waste_arrivals_3x3=large["waste_arrivals"])
    for metric in METRICS:
        pair[f"{metric}_2x2"] = small[metric]
        pair[f"{metric}_3x3"] = large[metric]
    pair.update(delta_steps=int(large["steps"]) - int(small["steps"]) if comparable else "",
                trace_3x3=large["trace"], error_2x2=small["error"], error_3x3=large["error"])
    return pair


def summarize(pairs):
    summary = []
    for scenario, ((probability, paper_small), paper_large) in enumerate(zip(PAPER_2X2, PAPER_3X3), 1):
        cases = [pair for pair in pairs if pair["scenario"] == scenario]
        complete = [pair for pair in cases if pair["delta_steps"] != ""]
        row = dict(scenario=scenario, output_percent=probability, complete_pairs=len(complete), total=len(cases))
        for metric in ("steps", "last_detect", "steps_after_last_detect", "mean_loop_ms"):
            for suffix in ("2x2", "3x3"):
                key = f"{metric}_{suffix}"
                digits = 6 if metric == "mean_loop_ms" else 2
                label = key if metric == "mean_loop_ms" else f"mean_{key}"
                row[label] = f"{mean(float(pair[key]) for pair in complete):.{digits}f}" if complete else ""
        row["mean_delta_steps"] = f"{mean(pair['delta_steps'] for pair in complete):.2f}" if complete else ""
        row.update(paper_steps_2x2=f"{paper_small:.2f}", paper_steps_3x3=f"{paper_large:.2f}")
        summary.append(row)
    return summary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("results_directory", type=Path)
    args = parser.parse_args()
    exe, directory = args.executable.resolve(strict=True), args.results_directory.resolve()
    cases = read_cases()
    (directory / "traces").mkdir(parents=True, exist_ok=False)
    pairs = []
    with TemporaryDirectory(dir=directory) as temp:
        scratch = Path(temp)
        (scratch / "traces").mkdir()
        for case in cases:
            pair = compare_case(exe, directory, scratch, case)
            pairs.append(pair)
            print(f"s{pair['scenario']}/{pair['seed']} {pair['pattern']} "
                  f"2x2={pair['status_2x2']}:{pair['steps_2x2']} "
                  f"3x3={pair['status_3x3']}:{pair['steps_3x3']}")
    write_csv(directory / "pairs.csv", pairs)
    write_csv(directory / "summary.csv", summarize(pairs))
    return int(any(pair["delta_steps"] == "" for pair in pairs))


if __name__ == "__main__":
    raise SystemExit(main())
