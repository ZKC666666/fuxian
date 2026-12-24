"""核对独立高负载输入。只使用几何与分支清单，不读实验结果。"""
from collections import Counter, defaultdict
from pathlib import Path
import sys

from check_impact import read
from check_site_replay import ROOT, key, ports
from verify_swap import verify


def validate(root):
    history = verify(ROOT / "swap_results")
    rows = {}
    layouts, wiring, draws = {}, {}, {}
    variants = defaultdict(set)
    for r in read(root / "replica" / "inputs.csv"):
        k = key(r)
        layout, variant, level = k
        n = r["n"]
        cells = frozenset(ports(r).values())
        assert k not in rows and level in {"random", "reverse"}
        assert len(cells) == 2*n and n in (15, 16)
        assert all(0 <= x < 30 and 0 <= y < 30 and (x in (0,29) or y in (0,29)) for x,y in cells)
        assert history.setdefault(cells, layout) == layout, (layout, history[cells])
        assert layouts.setdefault(layout, (n, cells)) == (n, cells)
        assert wiring.setdefault((layout, level), r["ports"]) == r["ports"]
        assert len(r["outcomes"]) == n and set(r["outcomes"]) <= set("OW")
        assert draws.setdefault((layout, variant), r["outcomes"]) == r["outcomes"]
        variants[layout, level].add(variant)
        rows[k] = r
    assert len(history) == 896 and len(rows) == 1024
    assert Counter(n for n,_ in layouts.values()) == {15:32,16:32}
    assert len(wiring) == len(set(wiring.values())) == 128
    assert all(draws == {f"draw{i}" for i in range(8)} for draws in variants.values())
    print("64 fresh layouts, 128 pairings, 1024 paired inputs verified")
    return rows


if __name__ == "__main__":
    validate(Path(sys.argv[1]))
