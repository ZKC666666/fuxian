"""锁定两个批次，按物理入口集合核对隔离性。"""
from collections import Counter, defaultdict
from adaptive_inputs import ROOT, OUT, footprints
from check_impact import read
from adaptive_stats import key

DEST = ROOT/"recheck_results"


def check_fresh():
    history = set()
    for path in ROOT.glob("**/inputs.csv"):
        if path.parent != DEST and "out" not in path.parts:
            history.update(footprints(path).values())
    assert len(history) >= 32
    layouts = footprints(DEST/"inputs.csv")
    assert len(layouts) == len(set(layouts.values())) == 64
    assert not history.intersection(layouts.values()), "reused entrance coordinates"
    cases, seed = {}, defaultdict(dict)
    wires = defaultdict(set)
    for row in read(DEST/"inputs.csv"):
        k = key(row)
        layout, variant, level = k
        assert k not in cases and level in ("reverse","random")
        assert row["n"] in (15,16) and layout.startswith(f"new{row['n']}_")
        assert variant in {f"draw{i}" for i in range(16)}
        assert len(row["outcomes"]) == row["n"] and set(row["outcomes"]) <= set("OW")
        ports = tuple(sorted(p.split("=")[-1] for p in row["ports"].split()))
        assert layouts[layout] == ports and len(set(ports)) == 2*row["n"]
        cases[k] = row
        wires[layout,level].add(row["ports"])
        seed[layout,variant][level] = row["outcomes"]
    assert len(cases) == 2048 and len(seed) == 1024
    assert Counter(r["n"] for r in cases.values()) == {15:1024,16:1024}
    assert all(s["random"] == s["reverse"] for s in seed.values())
    for layout in layouts:
        x,y = wires[layout,"reverse"], wires[layout,"random"]
        assert len(x) == len(y) == 1 and x != y
    print("verified",len(cases),"cases, 64 new layouts against",len(history),"prior coordinate sets")
    return cases


def regression():
    expected = {key(r):r for r in read(OUT/"runs.csv") if r["arm"]=="E" and not r["finish"]}
    actual = defaultdict(dict)
    for r in read(DEST/"regression/runs.csv"):
        k = key(r)
        arm = r["arm"]
        assert k in expected and arm not in actual[k]
        if arm == "E":
            assert all(r[field]==v for field,v in expected[k].items())
        actual[k][arm] = r
    assert len(actual) == len(expected) == 18 and all(set(a)==set("CEFG") for a in actual.values())
    for arm in "CEFG":
        print(arm,"old failures completed",sum(bool(a[arm]["finish"]) for a in actual.values()))


if __name__ == "__main__":
    check_fresh()
    regression()
