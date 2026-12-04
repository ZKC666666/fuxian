"""独立逐格复核 Table IV 并行混合案例。"""

from itertools import combinations
from pathlib import Path
import re
import sys


GROUPS = 9
BASE_INLETS = (
    (0, 3), (0, 5), (0, 9), (0, 11), (0, 15), (0, 17),
    (29, 3), (29, 5), (29, 9), (29, 11), (29, 15), (29, 17),
    (9, 0), (11, 0), (15, 0), (17, 0), (9, 29), (11, 29),
)


def require(condition, message):
    if not condition:
        raise ValueError(message)


def electrodes(anchor, side, board):
    x, y = anchor
    require(0 < side <= board, f"invalid footprint side: {side}")
    cells = {(a, b) for a in range(x, x + side) for b in range(y, y + side)}
    require(all(0 <= a < board and 0 <= b < board for a, b in cells),
            f"footprint outside array: {anchor}, side={side}")
    return cells


def separated(first, second):
    return all(max(abs(x - a), abs(y - b)) > 1 for x, y in first for a, b in second)


def board_side(groups, droplet_side):
    require(groups in (9, 15, 25), "expected 9, 15 or 25 groups")
    return (30 if groups == GROUPS else 60) * droplet_side


def inlet_anchors(groups, droplet_side):
    base = list(BASE_INLETS) if groups == GROUPS else []
    if not base:
        per_edge, extra_edges = divmod(groups, 4)
        for group in range(groups):
            row, edge = divmod(group, 4)
            count = per_edge + (edge < extra_edges)
            slot = (2 * row + 1) * 9 // (2 * count)
            center = 4 + 6 * slot
            for along in (center - 1, center + 1):
                base.append(((0, along), (59, along), (along, 0), (along, 59))[edge])
    return [(x * droplet_side, y * droplet_side) for x, y in base]


def read_trace(path, droplet_side=2, group_count=GROUPS):
    text = path.read_text(encoding="utf-8")
    board = board_side(group_count, droplet_side)
    lines = text.splitlines()
    require(lines and lines[0] == f"board={board} droplet_side={droplet_side} clearance=1 "
            f"output=({board - droplet_side},0) mix_cycles=3 detect_cycles=2",
            "unexpected pilot settings")
    positions, active = [{}], [{}]
    for line in lines:
        if not line.startswith("step="):
            continue
        stage, rest = line.split(" positions_end:")
        require(stage.startswith(f"step={len(positions)} "), "nonconsecutive step")
        droplets, modules, _ = rest.split(" | ")
        anchors = re.findall(r"d(\d+)@\((\d+),(\d+)\)", droplets)
        frame = {int(key): (int(x), int(y)) for key, x, y in anchors}
        require(len(frame) == len(anchors), "duplicate droplet in frame")
        positions.append(frame)
        entries = re.findall(r"(-?\d+)@\((\d+),(\d+)\):(\d+)", modules)
        active.append({int(key): electrodes((int(x), int(y)), int(module_side), board)
                       for key, x, y, module_side in entries})
    intervals = re.findall(
        r"^group (\d+) mix=(\d+)\.\.(\d+) detect=(\d+)\.\.(\d+) "
        r"(?P<port>output|waste)_dispatch=(\d+) (?P=port)_arrival=(\d+)$", text, re.M)
    require(len(intervals) == group_count and lines[-1] == f"complete steps={len(positions) - 1}",
            "trace does not report completion for all groups")
    groups = [(*map(int, row[:5]), row[5], *map(int, row[6:])) for row in intervals]
    return positions, active, groups


def audit_groups(frames, intervals, pattern, droplet_side):
    owners = [{} for _ in frames]
    group_count = len(pattern)
    edge = board_side(group_count, droplet_side) - droplet_side
    inlets = inlet_anchors(group_count, droplet_side)
    for group, (key, mix_start, mix_end, detect_start, detect_end, terminal, dispatch, arrival) in enumerate(intervals):
        require(key == group + 1 and 0 < mix_start < mix_end < detect_start < detect_end < dispatch <= arrival
                and arrival + 1 < len(frames), "bad group operation order")
        require(mix_end - mix_start == 3 and detect_end - detect_start == 2, "wrong operation duration")
        a, b = 2 * group + 1, 2 * group + 2
        mixed, detected = 2 * group_count + key, 3 * group_count + key
        for step in range(mix_start, mix_end):
            owners[step][a] = owners[step][b] = key
        for step in range(detect_start, detect_end):
            owners[step][mixed] = key
        require(all(frames[2][liquid] == inlets[liquid - 1] for liquid in (a, b)),
                "wrong dispense anchor")
        require(a in frames[mix_end - 1] and b in frames[mix_end - 1]
                and a not in frames[mix_end] and b not in frames[mix_end]
                and mixed in frames[mix_end], "missing Mix result or consumed inputs")
        require(frames[detect_end - 1][mixed] == frames[detect_end][detected]
                and mixed not in frames[detect_end], "Detect changed the footprint position")
        expected = "output" if pattern[group] == "O" else "waste"
        port = (edge, 0) if terminal == "output" else (0, edge)
        require(terminal == expected and frames[arrival][detected] == port and detected not in frames[arrival + 1],
                f"group {key} was not removed from its expected {expected} port")
    require(not frames[-1] and max(row[-1] for row in intervals) + 1 == len(frames) - 1,
            "leftover droplets or wrong completion step")
    return owners


def audit_movement(frames, blockages, owners, droplet_side, board):
    earlier, previous = {}, {}
    for step, (positions, active, owner) in enumerate(zip(frames, blockages, owners)):
        current = {key: electrodes(anchor, droplet_side, board) for key, anchor in positions.items()}
        for first, second in combinations(current.values(), 2):
            require(separated(first, second), f"insufficient droplet clearance at step {step}")
        expected_members = {frozenset(key for key in owner if owner[key] == group)
                            for group in owner.values()}
        actual_members = []
        for module, region in active.items():
            members = [key for key, cells in current.items() if cells & region]
            require(all(current[key] <= region for key in members),
                    f"partial droplet footprint inside a running module at step {step}")
            if module > 0:
                actual_members.append(frozenset(members))
            else:
                require(not members, f"covered inlet at step {step}")
        require(len(actual_members) == len(expected_members) and set(actual_members) == expected_members,
                    f"unrelated droplet in active module at step {step}")
        for key, cells in current.items():
            if key not in previous or cells == previous[key]:
                continue
            x, y = frames[step - 1][key]
            a, b = positions[key]
            require(abs(x - a) + abs(y - b) == 1, f"droplet {key} jumped at step {step}")
            require(all(not cells & region for region in blockages[step - 1].values()),
                    f"droplet {key} crossed a blockage at step {step}")
            for snapshot in (previous, earlier):
                require(all(separated(cells, other) for other_key, other in snapshot.items()
                            if other_key != key and other_key in previous),
                        f"droplet {key} crossed another droplet's prior footprint at step {step}")
        earlier, previous = previous, current


def audit_trace(path, pattern, droplet_side=2):
    require(droplet_side in (2, 3), "expected droplet side 2 or 3")
    require(set(pattern) <= {"O", "W"}, "expected one O/W letter per group")
    group_count = len(pattern)
    board = board_side(group_count, droplet_side)
    frames, active, intervals = read_trace(path, droplet_side, group_count)
    owners = audit_groups(frames, intervals, pattern, droplet_side)
    audit_movement(frames, active, owners, droplet_side, board)
    terminal_wait = 0
    for key, *_, dispatch, arrival in intervals:
        droplet = 3 * group_count + key
        if dispatch != arrival:
            terminal_wait += sum(frames[step][droplet] == frames[step - 1][droplet]
                                 for step in range(dispatch, arrival + 1))
    return dict(steps=len(frames) - 1, last_detect=max(row[4] for row in intervals),
                last_arrival=max(row[-1] for row in intervals), terminal_wait=terminal_wait,
                output_arrivals=sum(row[5] == "output" for row in intervals),
                waste_arrivals=sum(row[5] == "waste" for row in intervals))


if __name__ == "__main__":
    trace = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).with_name("scenario1_trace.txt")
    pattern = sys.argv[2] if len(sys.argv) > 2 else "O" * GROUPS
    droplet_side = int(sys.argv[3]) if len(sys.argv) > 3 else 2
    result = audit_trace(trace, pattern, droplet_side)
    print(f"Audited {result['steps']} steps, {result['output_arrivals']} outputs, "
          f"{result['waste_arrivals']} waste, {trace}")
