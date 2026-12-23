"""检查新布局、分支和配对。只读输入。"""
from pathlib import Path
import sys

from check_impact import read
from check_site_replay import ROOT, key, ports

SIZES = {"normal": 384, "stress": 256, "dense": 256}


def verify(root):
    past = [ROOT/"preview_results"/"inputs.csv", ROOT/"cycle_results"/"fresh"/"inputs.csv"]
    past.extend(ROOT/"choice_results"/s/"inputs.csv" for s in SIZES)
    used = {frozenset(ports(r).values()): r["layout"] for f in past for r in read(f)}
    assert len(used) == 544
    layouts, draws, wiring = {}, {}, {}
    duplicates = set()
    for s, expected in SIZES.items():
        rows = list(read(root/s/"inputs.csv"))
        assert len(rows) == len({key(r) for r in rows}) == expected
        for row in rows:
            name, draw, pair = key(row)
            cells = frozenset(ports(row).values())
            assert len(cells) == 2*row["n"]
            assert layouts.setdefault(name, cells) == cells
            old = used.setdefault(cells, name)
            if old != name:
                duplicates.add((name, old))
            assert draws.setdefault((name, draw), row["outcomes"]) == row["outcomes"]
            assert wiring.setdefault((name, pair), row["ports"]) == row["ports"]
    assert not duplicates, sorted(duplicates)
    assert len(layouts) == 192 and len(set(wiring.values())) == len(wiring) == 448
    assert all(draws[name,"draw0"] != draws[name,"draw1"] for name in layouts)
    print("Verified 192 fresh layouts, 448 wirings, 896 inputs.")


if __name__ == "__main__":
    verify(Path(sys.argv[1]))
