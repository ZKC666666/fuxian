"""Check the four Puddle placement modes and write stage timings for Table III."""

import argparse
import csv
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "table_iii_v1_25"))
from analyze_placement import audit_trace, operation, require, xy


DEFAULT_COMBINE = ((2, 0), (0, 0))
FIXED_OFFSETS = ((3, 3), (9, 9))


def point_text(point):
    return f"{point[0]}:{point[1]}"


def movements(positions, key, first, last):
    path = [frame[key] for frame in positions[first - 1:last]]
    moves = sum(a != b for a, b in zip(path, path[1:]))
    return moves, last - first - moves


def summarize(path, mode, combine_offsets, agitate_offsets):
    trace = json.loads(path.read_text(encoding="utf-8"))
    positions, operations = audit_trace(trace)
    rows = []
    for group, expected_combine in enumerate(combine_offsets):
        a, b = 2 * group, 2 * group + 1
        merged, mixed, detected = 4 + 3 * group, 5 + 3 * group, 6 + 3 * group
        combine, combine_module = operation(operations, f"combine({a}, {b})", 1)
        agitate, agitate_module = operation(operations, f"agitate({merged})", 4)
        detect, _ = operation(operations, f"detect({mixed}) -> Output", 2)
        output, _ = operation(operations, f"output({detected})", 1)
        actual_combine = xy(combine_module["location"])
        actual_agitate = xy(agitate_module["location"])
        require(actual_combine == expected_combine and xy(combine_module["dimensions"]) == (1, 3),
                f"{mode} group {group + 1}: unexpected Combine placement")
        require(xy(agitate_module["dimensions"]) == (2, 3), f"{mode}: wrong Agitate footprint")
        if agitate_offsets is not None:
            require(actual_agitate == agitate_offsets[group], f"{mode}: wrong fixed Agitate position")
        require(1 < combine < agitate and agitate + 4 <= detect and detect + 2 <= output,
                f"{mode} group {group + 1}: unexpected operation order")
        moves_a, waits_a = movements(positions, a, 1, combine - 1)
        moves_b, waits_b = movements(positions, b, 1, combine - 1)
        moves_merged, waits_merged = movements(positions, merged, combine, agitate - 1)
        moves_mixed, waits_mixed = movements(positions, mixed, agitate + 3, detect - 1)
        moves_detected, waits_detected = movements(positions, detected, detect + 1, output - 1)
        rows.append(dict(
            placement=mode, group=group + 1, combine_xy=point_text(actual_combine),
            agitate_xy=point_text(actual_agitate), before_combine_moves_a=moves_a,
            before_combine_waits_a=waits_a, before_combine_moves_b=moves_b,
            before_combine_waits_b=waits_b, combine_step=combine,
            to_agitate_moves=moves_merged, to_agitate_waits=waits_merged, agitate_first_step=agitate,
            to_detect_moves=moves_mixed, to_detect_waits=waits_mixed, detect_first_step=detect,
            to_output_moves=moves_detected, to_output_waits=waits_detected, output_step=output,
            total_steps=len(trace),
        ))
    require(max(row["output_step"] for row in rows) == len(trace), f"{mode}: unexpected tail after output")
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("default", type=Path)
    parser.add_argument("fixed_combine", type=Path)
    parser.add_argument("fixed_agitate", type=Path)
    parser.add_argument("both_fixed", type=Path)
    parser.add_argument("report", type=Path)
    args = parser.parse_args()
    modes = (
        (args.default, "default", DEFAULT_COMBINE, None),
        (args.fixed_combine, "near-inlets", FIXED_OFFSETS, None),
        (args.fixed_agitate, "fixed-agitate", DEFAULT_COMBINE, FIXED_OFFSETS),
        (args.both_fixed, "both-fixed", FIXED_OFFSETS, FIXED_OFFSETS),
    )
    require(all(args.report.resolve() != path.resolve() for path, *_ in modes),
            "the report path must differ from the trace paths")
    rows = [row for config in modes for row in summarize(*config)]
    with args.report.open("w", encoding="ascii", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=rows[0].keys(), lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)
    print(f"Validated four traces and wrote {len(rows)} group rows to {args.report}")


if __name__ == "__main__":
    main()
