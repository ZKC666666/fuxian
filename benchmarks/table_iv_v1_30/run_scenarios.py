"""运行并核对 Table IV 的 60×60、2×2 液滴、9 组混合四场景。"""

import argparse
import csv
from pathlib import Path
from statistics import mean
import subprocess
import sys


sys.path.insert(0, str(Path(__file__).resolve().parent.with_name("table_iv_v1_29")))
from check_trace import GROUPS, audit_trace, board_side, require


PAPER = ((100, 228.00), (90, 240.80), (70, 188.80), (50, 212.00))


def invoke(args):
    try:
        result = subprocess.run(args, capture_output=True, text=True, timeout=30, check=False)
    except subprocess.TimeoutExpired:
        return {}, "wall_timeout", "process exceeded 30 seconds"
    line = result.stdout.strip()
    fields = dict(token.split("=", 1) for token in line.split() if "=" in token)
    if result.returncode:
        status = "timeout" if fields.get("status") == "timeout" else "failed"
        return fields, status, result.stderr.strip() or line
    return fields, fields.get("status", "failed"), result.stderr.strip()


def run_case(exe, directory, scenario, probability, seed, *, droplet_side=2,
             groups=GROUPS, fixed_pattern=None):
    trace = Path("traces") / f"s{scenario}_{seed}.txt"
    board = board_side(groups, droplet_side)
    if fixed_pattern is None:
        mode = ["--table-iv-scenario"] if groups == GROUPS else ["--table-iv-scale", str(groups)]
        args = [str(exe), *mode, str(scenario), str(seed)]
        expected = dict(scenario=str(scenario), output_percent=str(probability), seed=str(seed))
        if groups != GROUPS:
            expected.update(groups=str(groups), board=str(board), droplet_side=str(droplet_side))
    else:
        args = [str(exe), "--table-iv-pattern", str(droplet_side), fixed_pattern]
        expected = dict(board=str(board), droplet_side=str(droplet_side), pattern=fixed_pattern)
    measured, status, error = invoke(args)
    replay, replay_status, replay_error = invoke([*args, str(directory / trace)])
    pattern = measured.get("pattern", replay.get("pattern", ""))
    row = dict(scenario=scenario, output_percent=probability, seed=seed, pattern=pattern,
               status=status, steps=measured.get("steps", ""), output_arrivals=measured.get("output_arrivals", ""),
               waste_arrivals=measured.get("waste_arrivals", ""), last_detect=measured.get("last_detect", ""),
               last_arrival=measured.get("last_arrival", ""), last_removed="", steps_after_last_detect="",
               terminal_wait="", mean_loop_ms="", trace=trace.as_posix() if (directory / trace).is_file() else "",
               error=" | ".join(message for message in (error, replay_error) if message))
    if groups != GROUPS:
        row.update(groups=groups, board=board, droplet_side=droplet_side,
                   route_requests=measured.get("route_requests", ""), route_arrivals=measured.get("route_arrivals", ""))
    try:
        require(status == replay_status, f"measured and replay statuses differ: {status}, {replay_status}")
        if status != "complete":
            return row
        require({key: value for key, value in measured.items() if key != "loop_us"} == replay,
                "measured and replay milestones differ")
        require(all(measured[key] == value for key, value in expected.items()), "wrong trial input")
        require(len(pattern) == groups, "wrong pattern length")
        if groups != GROUPS:
            require(int(measured["route_requests"]) == int(measured["route_arrivals"]) == 4 * groups,
                    "unexpected number of dispatched or completed routes")
        checked = audit_trace(directory / trace, pattern, droplet_side)
        steps, detected = checked["steps"], checked["last_detect"]
        for key in ("steps", "last_detect", "last_arrival", "output_arrivals", "waste_arrivals"):
            require(checked[key] == int(measured[key]), f"trace and program disagree about {key}")
        require(groups != GROUPS or droplet_side != 2 or scenario != 1 or steps == 110,
                "2×2 all-Output case changed from the v1.29 result")
        row.update(last_removed=checked["last_arrival"] + 1, steps_after_last_detect=steps - detected,
                   terminal_wait=checked["terminal_wait"], mean_loop_ms=f"{int(measured['loop_us']) / (steps * 1000):.6f}")
    except (OSError, ValueError, KeyError) as issue:
        row.update(status="validation_failed", error=str(issue))
    return row


def write_csv(path, rows):
    with path.open("w", encoding="utf-8", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=rows[0].keys(), lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)


def summarize(rows, paper=PAPER):
    summary = []
    for scenario, (probability, paper_steps) in enumerate(paper, 1):
        cases = [case for case in rows if case["scenario"] == scenario]
        complete = [case for case in cases if case["status"] == "complete"]
        entry = dict(scenario=scenario, output_percent=probability, complete=len(complete),
                     total=len(cases), min_steps="", max_steps="", mean_steps="",
                     mean_last_detect="", mean_last_removed="", mean_steps_after_last_detect="",
                     mean_terminal_wait="", mean_loop_ms="", paper_mean_steps=f"{paper_steps:.2f}")
        if complete:
            numbers = [int(case["steps"]) for case in complete]
            entry.update(min_steps=min(numbers), max_steps=max(numbers))
            for metric in ("steps", "last_detect", "last_removed", "steps_after_last_detect",
                           "terminal_wait", "loop_ms"):
                field = "mean_loop_ms" if metric == "loop_ms" else metric
                digits = 6 if metric == "loop_ms" else 2
                entry[f"mean_{metric}"] = f"{mean(float(case[field]) for case in complete):.{digits}f}"
        summary.append(entry)
    return summary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("results_directory", type=Path)
    args = parser.parse_args()
    exe, directory = args.executable.resolve(strict=True), args.results_directory.resolve()
    (directory / "traces").mkdir(parents=True, exist_ok=False)
    rows = []
    for scenario, (probability, _) in enumerate(PAPER, 1):
        for repeat in range(5):
            seed = 1400 + 100 * (scenario - 1) + repeat
            row = run_case(exe, directory, scenario, probability, seed)
            rows.append(row)
            print(f"scenario={scenario} seed={seed} pattern={row['pattern']} "
                  f"status={row['status']} steps={row['steps']}")
    write_csv(directory / "trials.csv", rows)
    write_csv(directory / "summary.csv", summarize(rows))
    return int(any(row["status"] != "complete" for row in rows))


if __name__ == "__main__":
    raise SystemExit(main())
