import argparse
import csv
from collections import deque
from itertools import combinations, groupby, product
from pathlib import Path

Point = tuple[int, int]
Positions = tuple[Point, Point, Point]
State = tuple[Positions, Positions]

START: Positions = ((2, 3), (4, 3), (4, 1))
GOAL: Positions = ((6, 3), (0, 3), (4, 1))
OPEN = {(x, 3) for x in range(7)} | {(4, 2), (4, 1), (5, 1), (6, 1)}
MOVES = ((0, 0), (1, 0), (-1, 0), (0, 1), (0, -1))


def separated(first: Point, second: Point) -> bool:
    return max(abs(first[0] - second[0]), abs(first[1] - second[1])) >= 2


def safe_step(proposed: Positions, current: Positions, previous: Positions) -> bool:
    for first, second in combinations(range(3), 2):
        a, b = proposed[first], proposed[second]
        if not (separated(a, b) and separated(a, current[second]) and
                separated(b, current[first]) and separated(a, previous[second]) and
                separated(b, previous[first])):
            return False
    return True


def choices(point: Point) -> tuple[Point, ...]:
    x, y = point
    return tuple((x + dx, y + dy) for dx, dy in MOVES if (x + dx, y + dy) in OPEN)


def search(c_fixed: bool) -> tuple[list[Positions], int]:
    start = (START, START)
    queue = deque([start])
    parent: dict[State, State | None] = {start: None}
    while queue:
        state = queue.popleft()
        current, previous = state
        if current == GOAL:
            route = []
            while state is not None:
                route.append(state[0])
                state = parent[state]
            return list(reversed(route)), len(parent)
        destinations = [
            (point,) if point == GOAL[i] else choices(point)
            for i, point in enumerate(current[:2])
        ]
        destinations.append((START[2],) if c_fixed else choices(current[2]))
        for proposed in product(*destinations):
            candidate = proposed, current
            if candidate not in parent and safe_step(proposed, current, previous):
                parent[candidate] = state
                queue.append(candidate)
    return [], len(parent)


def check_route(route: list[Positions]) -> None:
    if route[0] != START:
        raise ValueError("unexpected start")
    previous = current = START
    for step, proposed in enumerate(route[1:], 1):
        if not safe_step(proposed, current, previous):
            raise ValueError(f"step {step}: separation violated")
        for i, (start, end) in enumerate(zip(current, proposed)):
            if end not in choices(start) or (i < 2 and start == GOAL[i] and end != start):
                raise ValueError(f"step {step}: illegal movement from {start} to {end}")
        previous, current = current, proposed


def audit_trace(path: Path) -> None:
    with path.open(newline="") as stream:
        for (router, scenario), group in groupby(csv.DictReader(stream), lambda row: (
                row["router"], row["scenario"])):
            rows = list(group)
            if [int(row["step"]) for row in rows] != list(range(len(rows))):
                raise ValueError(f"{path}: missing or unordered step")
            route = [tuple((int(row[f"{name}_x"]), int(row[f"{name}_y"])) for name in "abc")
                     for row in rows]
            check_route(route)
            if scenario == "parked" and any(step[2] != START[2] for step in route):
                raise ValueError(f"{path}: C moved in the parked case")
            visits_bay = [step for step, positions in enumerate(route) if positions[1] == (4, 1)]
            print(f"{router} {scenario}: steps={len(route) - 1}, complete={route[-1] == GOAL},"
                  f" final={route[-1]}, spacing_violations=0, B_deepest={visits_bay},"
                  f" failed_pair_searches={rows[-1]['pair_failures']}")


def main() -> None:
    parser = argparse.ArgumentParser(description="Exhaust and audit the three-droplet shared bay")
    parser.add_argument("traces", type=Path, nargs="*")
    args = parser.parse_args()
    fixed, fixed_states = search(c_fixed=True)
    flexible, flexible_states = search(c_fixed=False)
    if fixed or not flexible:
        raise ValueError("expected an unsolvable fixed case and a solvable flexible case")
    print(f"C fixed: no solution; exhausted {fixed_states} states")
    print(f"C flexible: shortest route is {len(flexible) - 1} steps; {flexible_states} states discovered")
    check_route(flexible)
    for step, (a, b, c) in enumerate(flexible):
        print(f"{step:2d}  A={a}  B={b}  C={c}")
    for path in args.traces:
        audit_trace(path)


if __name__ == "__main__":
    main()
