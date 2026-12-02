"""Reproduce the A2 router stall, collect candidate checks, and verify the escape route."""

import argparse
import csv
import subprocess
from collections import defaultdict
from pathlib import Path
from tempfile import TemporaryDirectory


MOVEMENT_COLUMNS = (
    "droplet", "previous_x", "previous_y", "from_x", "from_y", "to_x", "to_y",
    "target_x", "target_y",
)
REJECTION_POSITIONS = {
    "near_current": "from",
    "near_previous": "previous",
    "near_planned": "to",
}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def read_rows(path):
    with path.open(encoding="ascii", newline="") as stream:
        return list(csv.DictReader(stream))


def by_step(path):
    frames = defaultdict(list)
    for row in read_rows(path):
        frames[int(row["step"])].append(row)
    return frames


def signature(frame):
    return [tuple(row[key] for key in MOVEMENT_COLUMNS) for row in frame]


def require_cycle(frames, first, last, period, active_count):
    for step in range(first, last + 1):
        require(len(frames[step]) == active_count, f"Unexpected active count at step {step}")
        require(all(row["arrived"] == "0" and row["admitted"] == "0" for row in frames[step]),
                f"Cycle contains an arrival or admission at step {step}")
        require(signature(frames[step]) == signature(frames[first + (step - first) % period]),
                f"Movement differs from the observed {period}-step cycle at step {step}")


def point(row, prefix):
    return int(row[f"{prefix}_x"]), int(row[f"{prefix}_y"])


def gap(a, b):
    return max(abs(a[0] - b[0]), abs(a[1] - b[1]))


def candidate_rows(frames, probes, first, period, separation):
    for step in range(first, first + period):
        frame = frames[step]
        for index, row in enumerate(frame):
            droplet = row["droplet"]
            watched = probes[droplet][step][index]
            for entry in filter(None, watched["candidates"].split(";")):
                coordinates, check = entry.split("=")
                tile = tuple(map(int, coordinates.split(":")))
                prefix = REJECTION_POSITIONS.get(check)
                match_in = frame[:index] if check == "near_planned" else frame
                blockers = [other["droplet"] for other in match_in
                            if other["droplet"] != droplet and prefix and
                            gap(point(other, prefix), tile) < separation]
                yield (step, droplet, *point(row, "from"), *point(row, "to"), *tile, check,
                       " ".join(blockers))


def verify_witness(workload, witness):
    positions, goals, blocked = {}, {}, set()
    for line in workload.read_text(encoding="ascii").splitlines():
        if line.startswith("case "):
            _, _, _, width, height, _, _, separation = line.split()
            width, height, separation = int(width), int(height), int(separation)
        elif line.startswith("block "):
            x, y, w, h = map(int, line.split()[1:])
            blocked.update((a, b) for a in range(x, x + w) for b in range(y, y + h))
        elif line.startswith("task "):
            step, sx, sy, tx, ty, droplet = map(int, line.split()[1:])
            require(step == 1, "The witness begins with all droplets present")
            positions[droplet], goals[droplet] = (sx, sy), (tx, ty)

    previous = positions.copy()
    rows = read_rows(witness)
    for step, row in enumerate(rows, 1):
        require(step == int(row["step"]), "Witness steps are not consecutive")
        droplet = int(row["droplet"])
        start, target = positions[droplet], point(row, "to")
        require(0 <= target[0] < width and 0 <= target[1] < height and target not in blocked,
                f"Witness enters a blocked or outside cell at step {step}")
        require(sum(abs(a - b) for a, b in zip(start, target)) == 1, "Witness move is not one electrode")
        planned = {**positions, droplet: target}
        for moving, proposed in planned.items():
            for other in positions:
                if moving == other:
                    continue
                require(all(gap(proposed, state[other]) >= separation
                            for state in (previous, positions, planned)),
                        f"Witness violates separation at step {step}")
        arrived = target == goals[droplet]
        require(int(row["arrived"]) == arrived, "Witness arrival disagrees with target")
        previous, positions = positions, planned
        if arrived:
            del positions[droplet]
    require(not positions, "Witness left droplets unfinished")
    return len(rows)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("output_directory", type=Path)
    args = parser.parse_args()
    exe = args.executable.resolve()
    output = args.output_directory.resolve()
    output.mkdir(parents=True, exist_ok=True)
    benchmarks = Path(__file__).resolve().parent
    original = benchmarks / "table_v_v1_17/workloads.txt"
    fixture = benchmarks / "table_v_v1_18/a2_stall.txt"

    def trace(workload, case, path, droplet=None):
        command = [str(exe), "--trace", str(workload), case, "1702", str(path)]
        if droplet:
            command.append(droplet)
        subprocess.run(command, check=True)
        return by_step(path)

    original_frames = trace(original, "A2", output / "a2_1702_trace.csv")
    require(original_frames[500][0]["completed_total"] == "10" and
            original_frames[500][0]["queued"] == "234" and
            any(row["arrived"] == "1" for row in original_frames[61]),
            "Original benchmark totals changed")
    require(all(row["arrived"] == "0" for step in range(62, 501)
                for row in original_frames[step]), "An arrival occurred after step 61")
    require_cycle(original_frames, 70, 500, 4, 6)

    with TemporaryDirectory() as tmp:
        probes = {}
        path = Path(tmp) / "watch.csv"
        for row in original_frames[70]:
            droplet = row["droplet"]
            probes[droplet] = trace(original, "A2", path, droplet)
            for step in range(1, 501):
                require(signature(probes[droplet][step]) == signature(original_frames[step]),
                        f"Watching droplet {droplet} changed movement at step {step}")
        with (output / "a2_cycle_candidates.csv").open("w", encoding="ascii", newline="") as stream:
            writer = csv.writer(stream, lineterminator="\n")
            writer.writerow(("step", "droplet", "from_x", "from_y", "to_x", "to_y",
                             "candidate_x", "candidate_y", "check", "matching_droplets"))
            writer.writerows(candidate_rows(original_frames, probes, 70, 4, 2))

    reduced = trace(fixture, "A2_stall", output / "a2_stall_trace.csv")
    require_cycle(reduced, 2, 80, 4, 5)
    kept = {row["droplet"] for row in reduced[2]}
    original_cycle = [signature([row for row in original_frames[step] if row["droplet"] in kept])
                      for step in range(70, 74)]
    require(any([signature(reduced[2 + i]) for i in range(4)] ==
                original_cycle[offset:] + original_cycle[:offset] for offset in range(4)),
            "Reduced workload did not preserve the recorded movement cycle")
    witness_steps = verify_witness(fixture, fixture.with_name("legal_witness.csv"))
    print(f"Verified both 4-step cycles and a legal {witness_steps}-step escape route.")


if __name__ == "__main__":
    main()
