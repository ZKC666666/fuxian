"""Validate the Table III parallel-mixing traces and summarize observed outcomes."""

import argparse
import csv
import json
import re
from itertools import combinations
from pathlib import Path


CASES = {
    "g2_s1": (2, 1, "OO", 37.50, "40"),
    "g2_s4": (2, 4, "OW", 35.32, "41"),
    "g3_s1": (3, 1, "OOO", 39.28, "48"),
    "g3_s4": (3, 4, "OWO", 39.36, "47"),
    "g4_s1": (4, 1, "OOOO", 73.98, "Fail"),
    "g4_s4": (4, 4, "OWOW", 66.22, "Fail"),
}
SUCCESS = {
    "cpp": r"Table III C\+\+ pilot complete, steps=(\d+)",
    "puddle": r"Table III Puddle pilot complete, ticks=(\d+), terminal_operations=\d+",
}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def read_fixture(path, groups, pattern):
    fields = [line.split() for line in path.read_text(encoding="ascii").splitlines()]
    require(fields[-1] == [pattern], f"{path}: unexpected branch list")
    values = {key: tuple(map(int, items)) for key, *items in fields[:-1]}
    require(len(values) == len(fields) - 1, f"{path}: duplicate input field")
    require((values["board"], values["groups"], values["mix_cycles"], values["detect_cycles"])
            == ((16,), (groups,), (5,), (2,)), f"{path}: mismatched input configuration")
    sources = [values[f"source_{group}_{side}"] for group in range(groups) for side in "ab"]
    return sources, {"O": values["output"], "W": values["waste"]}


def audit_positions(positions, previous, side=16):
    cells = []
    for key, (x, y, width, height) in positions.items():
        require(width >= 1 and height >= 1 and 0 <= x <= side - width and 0 <= y <= side - height,
                "liquid footprint outside board")
        cells.append([(a, b) for a in range(x, x + width) for b in range(y, y + height)])
        if key in previous:
            old_x, old_y, old_width, old_height = previous[key]
            require((width, height) == (old_width, old_height) and abs(old_x - x) + abs(old_y - y) <= 1,
                    f"illegal movement for liquid {key}")
    for first, second in combinations(cells, 2):
        require(all(max(abs(x - a), abs(y - b)) >= 2 for x, y in first for a, b in second),
                "insufficient same-step liquid separation")


def audit_cpp(path, sources, ports, pattern, complete):
    text = path.read_text()
    frames = []
    for line in text.splitlines():
        if not line.startswith("step="):
            continue
        header, rest = line.split(" positions_end:")
        require(header.startswith(f"step={len(frames) + 1} "), "nonconsecutive C++ trace steps")
        entries = re.findall(r"d(\d+)@\((\d+),(\d+)\)", rest.split("|")[0])
        positions = {int(key): (int(x), int(y), 1, 1) for key, x, y in entries}
        require(len(positions) == len(entries), "duplicate C++ liquid id")
        audit_positions(positions, frames[-1] if frames else {})
        frames.append(positions)
    if len(frames) >= 2:
        require(set(frames[1].values()) == {(*p, 1, 1) for p in sources}, "wrong C++ input locations")
    terminals = re.findall(r"^group (\d+) mix=(\d+)\.\.(\d+) detect=(\d+)\.\.(\d+) "
                           r"(output|waste)_dispatch=(\d+) (?:output|waste)_arrival=(\d+)$", text, re.M)
    if complete:
        require(len(terminals) == len(pattern) and not frames[-1], "C++ complete trace missing terminal records")
    for group, m1, m2, d1, d2, terminal, dispatch, arrival in terminals:
        group, m1, m2, d1, d2, dispatch, arrival = map(int, (group, m1, m2, d1, d2, dispatch, arrival))
        branch = pattern[group - 1]
        require((terminal == "output") == (branch == "O"), "C++ took the wrong branch")
        require(m2 - m1 == 5 and d2 - d1 == 2 and m2 < d1 < d2 < dispatch <= arrival < len(frames),
                "unexpected C++ operation duration or order")
        liquid = 3 * len(pattern) + group
        require(frames[arrival - 1].get(liquid, ())[:2] == ports[branch] and liquid not in frames[arrival],
                "C++ output/waste was not removed at its port")
    return len(frames), len(terminals) if complete else None


def audit_puddle(path, sources, ports, pattern, complete):
    trace = json.loads(path.read_text(encoding="utf-8"))
    previous = {}
    operations = {}
    finished = set()
    for index, frame in enumerate(trace, 1):
        positions = {}
        for item in frame["droplets"]:
            key = item["id"]["id"]
            loc, dim = item["location"], item["dimensions"]
            positions[key] = (loc["x"], loc["y"], dim["x"], dim["y"])
        require(len(positions) == len(frame["droplets"]), "duplicate Puddle liquid id")
        audit_positions(positions, previous)
        if index == 1:
            require(positions == {key: (*p, 1, 1) for key, p in enumerate(sources)}, "wrong Puddle input locations")
        for module in frame["modules"]:
            name = module["name"]
            operations.setdefault(name, []).append(index)
            if match := re.fullmatch(r"output\((\d+)\)", name):
                key = int(match[1])
                group, offset = divmod(key - len(sources), 3)
                require(offset == 2 and 0 <= group < len(pattern) and group not in finished, "wrong Puddle terminal id")
                loc = module["location"]
                require((loc["x"], loc["y"]) == ports[pattern[group]] and previous.get(key, ())[:2] == ports[pattern[group]]
                        and key not in positions, "Puddle output/waste was not removed at its port")
                finished.add(group)
        previous = positions
    for group, branch in enumerate(pattern):
        merged = len(sources) + 3 * group
        commands = ((f"combine({2*group}, {2*group+1})", 1), (f"agitate({merged})", 4),
                    (f"detect({merged+1}) -> {'Output' if branch == 'O' else 'Waste'}", 2), (f"output({merged+2})", 1))
        last = 1
        for name, duration in commands:
            steps = operations.get(name, [])
            if not steps and not complete:
                break
            require(steps and steps[0] > last and steps == list(range(steps[0], steps[0] + duration)),
                    f"unexpected timing for {name}")
            last = steps[-1]
    if complete:
        require(len(finished) == len(pattern) and not previous, "Puddle complete trace missing terminal operations")
    return len(trace), len(finished)


def classify(log, system):
    code, _, message = log.read_text(encoding="utf-8-sig").partition("\n")
    if code == "exit_code=0":
        match = re.search(SUCCESS[system], message)
        require(match, f"{log}: missing completion marker")
        return "complete", int(match[1]), "", ""
    error = message.strip().removeprefix('Error: "').removesuffix('"').removeprefix("Table III C++ pilot: ")
    if code.startswith("wall_timeout="):
        return "wall_timeout", None, "process", error
    step = re.search(r"after_step=(\d+)", error)
    if "step_limit" in error:
        return "step_limit", int(step[1]) if step else None, "simulation", error
    stage = "routing" if "RouteError" in error else "placement" if "PlaceError" in error else "simulation"
    return "runtime_error", int(step[1]) if step else None, stage, error


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("results_dir", type=Path, help="directory with traces/, logs/ and inputs/")
    parser.add_argument("summary", type=Path)
    args = parser.parse_args()
    rows = []
    for case, (groups, scenario, pattern, paper_cpp, paper_puddle) in CASES.items():
        data = read_fixture(args.results_dir / "inputs" / f"{case}.txt", groups, pattern)
        for system, extension, audit, paper in (("cpp", "txt", audit_cpp, paper_cpp),
                                                ("puddle", "json", audit_puddle, paper_puddle)):
            trace = args.results_dir / "traces" / f"{case}_{system}.{extension}"
            log = args.results_dir / "logs" / f"{case}_{system}.log"
            status, steps, stage, error = classify(log, system)
            traced, terminals = audit(trace, *data, pattern, status == "complete") if trace.exists() else (0, None)
            require(status != "complete" or (traced == steps and terminals == groups), f"{case}/{system}: trace/log mismatch")
            require(status != "runtime_error" or steps is None or traced == steps, f"{case}/{system}: error/trace mismatch")
            rows.append(dict(case=case, groups=groups, scenario=scenario, branches=pattern, system=system,
                             status=status, completed_steps=steps if status == "complete" else "",
                             trace_steps=traced, terminal_operations=terminals, failure_stage=stage,
                             error=error, paper_steps=paper))
    with args.summary.open("w", encoding="utf-8", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=rows[0].keys(), lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)
    print(f"Audited {len(rows)} results in {args.summary}")


if __name__ == "__main__":
    main()
