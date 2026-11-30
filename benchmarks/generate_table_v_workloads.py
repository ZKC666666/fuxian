"""Generate the fixed A1 and A2 routing workloads for the simulator."""

import argparse
import random
from collections import deque
from pathlib import Path


SIDE = 20
STEPS = 500
CAPACITY = 6
SEPARATION = 2
CELLS = [(x, y) for y in range(SIDE) for x in range(SIDE)]


def connected(cells):
    free = set(cells)
    pending = deque([cells[0]])
    free.remove(cells[0])
    while pending:
        x, y = pending.popleft()
        for point in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)):
            if point in free:
                free.remove(point)
                pending.append(point)
    return not free


def make_layout(rng, count):
    for _ in range(100):
        rectangles, blocked = [], set()
        for _ in range(500):
            if len(rectangles) == count:
                break
            width, height = rng.randint(2, 5), rng.randint(2, 5)
            x, y = rng.randrange(SIDE - width + 1), rng.randrange(SIDE - height + 1)
            cells = {(col, row) for col in range(x, x + width) for row in range(y, y + height)}
            if blocked.isdisjoint(cells):
                rectangles.append((x, y, width, height))
                blocked.update(cells)
        free = [point for point in CELLS if point not in blocked]
        if len(rectangles) == count and free and connected(free):
            return rectangles, free
    raise RuntimeError("Could not generate a connected layout with nonoverlapping blockages")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    path = parser.parse_args().output
    with path.open("w", encoding="ascii", newline="\n") as stream:
        stream.write("# case NAME SEED WIDTH HEIGHT STEPS CAPACITY SEPARATION\n")
        stream.write("# block X Y WIDTH HEIGHT\n# task STEP SOURCE_X SOURCE_Y TARGET_X TARGET_Y\n")
        for name, count in (("A1", 1), ("A2", 10)):
            for seed in range(1700, 1705):
                rng = random.Random(seed)
                blocks, free = make_layout(rng, count)
                stream.write(f"\ncase {name} {seed} {SIDE} {SIDE} {STEPS} {CAPACITY} {SEPARATION}\n")
                for x, y, width, height in blocks:
                    stream.write(f"block {x} {y} {width} {height}\n")
                for step in range(1, STEPS + 1, 2):
                    (sx, sy), (tx, ty) = rng.sample(free, 2)
                    stream.write(f"task {step} {sx} {sy} {tx} {ty}\n")
                stream.write("end\n")


if __name__ == "__main__":
    main()
