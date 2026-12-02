"""Generate fixed tasks and dynamic blockage requests for Table VI."""

import argparse
import random
from pathlib import Path

from generate_table_v_workloads import SEPARATION, STEPS, largest_component, make_layout


def area(rectangle):
    return rectangle[2] * rectangle[3]


def density_allowed(covered, cells):
    return 20 * cells <= 100 * covered <= 40 * cells


def make_pool(rng, side, pool_size, initial_count):
    for _ in range(100):
        pool, _ = make_layout(rng, side, pool_size, require_all_connected=False, max_draws=10 * pool_size)
        initial = pool[:initial_count]
        if density_allowed(sum(map(area, initial)), side * side):
            return pool, initial
    raise RuntimeError(f"Could not generate an initial {side} by {side} layout at 20% to 40% coverage")


def write_changes(stream, rng, side, pool, initial, min_count, max_count):
    active = set(initial)
    covered = sum(map(area, initial))
    for step in range(1, STEPS + 1):
        if rng.random() >= 0.10:
            continue
        candidates = []
        for rectangle in pool:
            add = rectangle not in active
            direction = 1 if add else -1
            next_covered = covered + direction * area(rectangle)
            if min_count <= len(active) + direction <= max_count and density_allowed(next_covered, side * side):
                candidates.append((rectangle, add, next_covered))
        if not candidates:
            raise RuntimeError(f"No legal blockage request at step {step} on the {side} by {side} layout")
        rectangle, add, covered = rng.choice(candidates)
        operation = "add" if add else "remove"
        stream.write(f"{operation} {step} {' '.join(map(str, rectangle))}\n")
        if add:
            active.add(rectangle)
        else:
            active.remove(rectangle)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--remaining", action="store_true", help="generate B3 through B5 instead of B1 and B2")
    args = parser.parse_args()
    # Board side, minimum and maximum blockage counts, initial count, and pool size.
    small = (20, 4, 12, 8, 16)
    medium = (80, 150, 170, 160, 185)
    large = (300, 1800, 2000, 1900, 2200)
    if args.remaining:
        cases = (("B3", 100, medium), ("B4", 100, large), ("B5", 400, large))
    else:
        cases = (("B1", 6, small), ("B2", 50, medium))
    with args.output.open("w", encoding="ascii", newline="\n") as stream:
        stream.write("# limits MIN_COUNT MAX_COUNT MIN_PERCENT MAX_PERCENT\n# add/remove STEP X Y WIDTH HEIGHT\n")
        for name, capacity, (side, min_count, max_count, initial_count, pool_size) in cases:
            releases = range(1, STEPS + 1, 2) if name == "B1" else [step for step in range(1, STEPS + 1) for _ in range(4)]
            first_seed = 2200 if side == 300 else 2100
            for seed in range(first_seed, first_seed + 5):
                rng = random.Random(seed)
                pool, initial = make_pool(rng, side, pool_size, initial_count)
                blocked = {(x, y) for sx, sy, w, h in initial for y in range(sy, sy + h) for x in range(sx, sx + w)}
                free = largest_component([(x, y) for y in range(side) for x in range(side) if (x, y) not in blocked])
                stream.write(f"\ncase {name} {seed} {side} {side} {STEPS} {capacity} {SEPARATION}\n")
                stream.write(f"limits {min_count} {max_count} 20 40\n")
                for x, y, width, height in initial:
                    stream.write(f"block {x} {y} {width} {height}\n")
                for step in releases:
                    (sx, sy), (tx, ty) = rng.sample(free, 2)
                    stream.write(f"task {step} {sx} {sy} {tx} {ty}\n")
                write_changes(stream, rng, side, pool, initial, min_count, max_count)
                stream.write("end\n")


if __name__ == "__main__":
    main()
