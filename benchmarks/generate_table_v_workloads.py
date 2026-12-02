"""Generate the fixed Table V routing workloads for the simulator."""

import argparse
import random
from collections import deque
from pathlib import Path


STEPS = 500
SEPARATION = 2


def largest_component(cells):
    remaining = set(cells)
    largest = set()
    for start in cells:
        if start not in remaining:
            continue
        component = {start}
        pending = deque([start])
        remaining.remove(start)
        while pending:
            x, y = pending.popleft()
            for point in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)):
                if point in remaining:
                    remaining.remove(point)
                    component.add(point)
                    pending.append(point)
        if len(component) > len(largest):
            largest = component
    return [point for point in cells if point in largest]


def make_layout(rng, side, count, *, require_all_connected):
    grid = [(x, y) for y in range(side) for x in range(side)]
    for _ in range(100):
        rectangles, blocked = [], set()
        for _ in range(500):
            if len(rectangles) == count:
                break
            width, height = rng.randint(2, 5), rng.randint(2, 5)
            x, y = rng.randrange(side - width + 1), rng.randrange(side - height + 1)
            cells = {(col, row) for col in range(x, x + width) for row in range(y, y + height)}
            if blocked.isdisjoint(cells):
                rectangles.append((x, y, width, height))
                blocked.update(cells)
        if len(rectangles) != count:
            continue
        open_cells = [point for point in grid if point not in blocked]
        free = largest_component(open_cells)
        if len(free) >= 2 and (not require_all_connected or len(free) == len(open_cells)):
            return rectangles, free
    raise RuntimeError("Could not generate a connected layout with nonoverlapping blockages")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--medium", action="store_true", help="generate A3 through A6 on an 80 by 80 grid")
    args = parser.parse_args()
    if args.medium:
        side, seeds = 80, range(1900, 1905)
        cases = (("A3", 28, 50), ("A4", 160, 50), ("A5", 28, 100), ("A6", 160, 100))
        releases = [step for step in range(1, STEPS + 1) for _ in range(4)]
    else:
        side, seeds = 20, range(1700, 1705)
        cases = (("A1", 1, 6), ("A2", 10, 6))
        releases = range(1, STEPS + 1, 2)

    with args.output.open("w", encoding="ascii", newline="\n") as stream:
        stream.write("# case NAME SEED WIDTH HEIGHT STEPS CAPACITY SEPARATION\n")
        stream.write("# block X Y WIDTH HEIGHT\n# task STEP SOURCE_X SOURCE_Y TARGET_X TARGET_Y\n")
        for name, count, capacity in cases:
            for seed in seeds:
                rng = random.Random(seed)
                blocks, free = make_layout(rng, side, count, require_all_connected=not args.medium)
                stream.write(f"\ncase {name} {seed} {side} {side} {STEPS} {capacity} {SEPARATION}\n")
                for x, y, width, height in blocks:
                    stream.write(f"block {x} {y} {width} {height}\n")
                for step in releases:
                    (sx, sy), (tx, ty) = rng.sample(free, 2)
                    stream.write(f"task {step} {sx} {sy} {tx} {ty}\n")
                stream.write("end\n")


if __name__ == "__main__":
    main()
