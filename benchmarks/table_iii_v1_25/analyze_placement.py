"""Verify and summarize the two Puddle placement traces for Table III."""

import argparse
import csv
import json
from itertools import combinations
from pathlib import Path


SOURCES = ((0, 3), (0, 5), (15, 9), (15, 11))
OUTPUT = (15, 0)
BOARD_SIDE = 16


def xy(location):
    return location["x"], location["y"]


def distance(a, b):
    return abs(a[0] - b[0]) + abs(a[1] - b[1])


def require(condition, message):
    if not condition:
        raise ValueError(message)


def audit_trace(trace):
    require(trace and not trace[-1]["droplets"], "the trace must end with an empty board")
    positions = []
    operations = {}
    previous = {}
    for step, frame in enumerate(trace, 1):
        droplets = {item["id"]["id"]: item for item in frame["droplets"]}
        require(len(droplets) == len(frame["droplets"]), f"step {step}: duplicate droplet id")
        points = {key: xy(item["location"]) for key, item in droplets.items()}
        footprints = []
        for key, (x, y) in points.items():
            w, h = xy(droplets[key]["dimensions"])
            require(w > 0 and h > 0 and 0 <= x <= BOARD_SIDE - w and 0 <= y <= BOARD_SIDE - h,
                    f"step {step}: droplet {key} is outside the board")
            footprints.append([(column, row) for row in range(y, y + h) for column in range(x, x + w)])
            if key in previous:
                require(distance(previous[key], (x, y)) <= 1, f"step {step}: droplet {key} jumps")
        for a, b in combinations(footprints, 2):
            require(all(max(abs(x - u), abs(y - v)) >= 2 for x, y in a for u, v in b),
                    f"step {step}: droplets violate separation")
        for module in frame["modules"]:
            name = module["name"]
            if name.startswith("output("):
                key = int(name[7:-1])
                require(xy(module["location"]) == OUTPUT and previous.get(key) == OUTPUT and key not in points,
                        f"step {step}: no confirmed removal at the output")
            operations.setdefault(name, []).append((step, module))
        previous = points
        positions.append(points)
    require(positions[0] == dict(enumerate(SOURCES)), "unexpected input ports")
    expected = {f"input -> {key}": 1 for key in range(4)}
    for name, duration in (
        ("combine(0, 1)", 1), ("combine(2, 3)", 1), ("agitate(4)", 4), ("agitate(7)", 4),
        ("detect(5) -> Output", 2), ("detect(8) -> Output", 2), ("output(6)", 1), ("output(9)", 1),
    ):
        expected[name] = duration
    require(operations.keys() == expected.keys(), "unexpected input, mixing, detection, or output operation")
    for name, duration in expected.items():
        operation(operations, name, duration)
    return positions, operations


def operation(operations, name, duration):
    events = operations[name]
    first = events[0][0]
    module = events[0][1]
    require([step for step, _ in events] == list(range(first, first + duration)),
            f"{name} must run for {duration} consecutive steps")
    require(all(placement == module for _, placement in events), f"{name} changed placement while running")
    return first, module


def summarize(trace, mode, offsets):
    positions, operations = audit_trace(trace)
    rows = []
    for group, offset in enumerate(offsets):
        a, b = 2 * group, 2 * group + 1
        merged, mixed, detected = 4 + 3 * group, 5 + 3 * group, 6 + 3 * group
        combine, module = operation(operations, f"combine({a}, {b})", 1)
        agitate, _ = operation(operations, f"agitate({merged})", 4)
        detect, _ = operation(operations, f"detect({mixed}) -> Output", 2)
        output, _ = operation(operations, f"output({detected})", 1)
        require(xy(module["location"]) == offset and xy(module["dimensions"]) == (1, 3),
                f"{mode} group {group + 1}: unexpected Combine placement")
        require(combine < agitate and agitate + 4 <= detect and detect + 2 <= output,
                f"{mode} group {group + 1}: unexpected operation order")
        for key, target in ((a, (offset[0], offset[1] + 2)), (b, offset)):
            path = [frame[key] for frame in positions[:combine - 1]]
            require(path[-1] == target, f"droplet {key} did not reach its Combine input")
            moves = sum(previous != current for previous, current in zip(path, path[1:]))
            rows.append(dict(
                placement=mode, group=group + 1, droplet=key,
                source_x=path[0][0], source_y=path[0][1], target_x=target[0], target_y=target[1],
                shortest_grid_steps=distance(path[0], target), moved_steps=moves,
                stationary_steps=len(path) - 1 - moves, combine_step=combine,
                ticks_between_combine_and_agitate=agitate - combine - 1,
                agitate_first_step=agitate, detect_first_step=detect,
                output_step=output, total_steps=len(trace),
            ))
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("default_trace", type=Path)
    parser.add_argument("fixed_trace", type=Path)
    parser.add_argument("report", type=Path)
    args = parser.parse_args()
    require(args.report.resolve() not in {args.default_trace.resolve(), args.fixed_trace.resolve()},
            "the report path must differ from the trace paths")
    rows = summarize(json.loads(args.default_trace.read_text()), "default", ((2, 0), (0, 0)))
    rows += summarize(json.loads(args.fixed_trace.read_text()), "near-inlets", ((3, 3), (9, 9)))
    with args.report.open("w", encoding="ascii", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=rows[0].keys(), lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)
    print(f"Validated both traces and wrote {len(rows)} per-droplet rows to {args.report}")


if __name__ == "__main__":
    main()
