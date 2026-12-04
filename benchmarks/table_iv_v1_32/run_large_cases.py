"""运行 Table IV 的 2×2 液滴、120×120 阵列、15 组和 25 组混合。"""

import argparse
from pathlib import Path
import sys


RUNNER = Path(__file__).resolve().parent.with_name("table_iv_v1_30")
sys.path.insert(0, str(RUNNER))
from run_scenarios import run_case, summarize, write_csv


PAPER = {
    15: ((100, 339.60), (90, 334.40), (70, 328.80), (50, 357.60)),
    25: ((100, 360.80), (90, 383.20), (70, 375.60), (50, 378.00)),
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("results_directory", type=Path)
    args = parser.parse_args()
    exe, directory = args.executable.resolve(strict=True), args.results_directory.resolve()
    directory.mkdir(parents=True, exist_ok=False)
    trials, summary = [], []
    for groups, paper in PAPER.items():
        case_dir = directory / f"g{groups}"
        (case_dir / "traces").mkdir(parents=True)
        rows = []
        for scenario, (probability, _) in enumerate(paper, 1):
            for repeat in range(5):
                seed = 1400 + 100 * (scenario - 1) + repeat
                row = run_case(exe, case_dir, scenario, probability, seed, groups=groups)
                if row["trace"]:
                    row["trace"] = f"g{groups}/" + row["trace"]
                rows.append(row)
                print(f"groups={groups} s{scenario}/{seed} {row['pattern']} "
                      f"{row['status']} steps={row['steps']}", flush=True)
        trials.extend(rows)
        summary.extend(dict(groups=groups, **row) for row in summarize(rows, paper))
    write_csv(directory / "trials.csv", trials)
    write_csv(directory / "summary.csv", summary)
    return int(any(row["status"] != "complete" for row in trials))


if __name__ == "__main__":
    raise SystemExit(main())
