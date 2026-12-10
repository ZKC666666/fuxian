import argparse
from pathlib import Path

Point = tuple[int, int]
Route = tuple[Point, Point]

WIDTH, HEIGHT = 40, 28
CAP = 400


def build_case(name: str, seed: int, droplets: int, pairs: int) -> str:
    open_cells: set[Point] = set()
    routes: list[Route] = []
    tile_count = droplets - pairs
    for tile in range(tile_count):
        tile_id = (tile + 11 * seed) % 35
        x, y = 8 * (tile_id % 5), 4 * (tile_id // 5) + 2
        mirror = (tile + seed) % 2 == 1

        def point(relative_x: int, relative_y: int = 0) -> Point:
            return (x + (6 - relative_x if mirror else relative_x), y + relative_y)

        open_cells.update(point(column) for column in range(7))
        if tile < pairs:
            open_cells.update((point(4, -1), point(4, -2)))
            routes.extend([(point(2), point(6)), (point(4), point(0))])
        else:
            # Vary a background trip without changing the array dimensions.
            routes.append((point(0), point(5 + (tile + seed) % 2)))

    header = f"case {name} {seed} {WIDTH} {HEIGHT} {CAP} {droplets} 2"
    lines = [header]
    for y in range(HEIGHT):
        right = 0
        while right < WIDTH:
            if (right, y) in open_cells:
                right += 1
                continue
            left = right
            while right < WIDTH and (right, y) not in open_cells:
                right += 1
            lines.append(f"block {left} {y} {right - left} 1")
    for droplet, (start, goal) in enumerate(routes, 1):
        lines.append(f"task 1 {start[0]} {start[1]} {goal[0]} {goal[1]} {droplet}")
    return "\n".join([*lines, "end", ""])


def small_cases() -> list[str]:
    return [
        build_case(f"{layout}_{scenario}", 0, drops, pairs)
        for layout, drops, pairs in (("side", 3, 1), ("double", 4, 2))
        for scenario in ("normal", "fault")
    ]


def scale_cases() -> list[str]:
    cases = []
    for drops in (4, 8, 16, 32):
        for seed in (0, 1, 2):
            cases.append(build_case(f"clear_{drops}_normal", seed, drops, 0))
            for family, pairs in (("one_bay", 1), ("parallel_bays", drops // 2)):
                for scenario in ("normal", "fault"):
                    cases.append(build_case(f"{family}_{drops}_{scenario}", seed, drops, pairs))
    return cases


def main() -> None:
    parser = argparse.ArgumentParser(description="Generate fixed multi-droplet passing workloads")
    parser.add_argument("suite", choices=["small", "scale"])
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    cases = small_cases() if args.suite == "small" else scale_cases()
    args.output.write_text("\n".join(cases), encoding="utf-8")


if __name__ == "__main__":
    main()
