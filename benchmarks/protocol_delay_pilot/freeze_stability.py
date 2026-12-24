"""固定旧现场和新分支，输出按接线分开的可复核清单。"""
from collections import defaultdict
from random import Random
from check_site_replay import ROOT, key
from check_impact import read, write

OLD = ROOT/"lookahead_results"
OUT = ROOT/"stability_results"
DRAWS = 128


def manifest():
    cuts = defaultdict(list)
    for r in read(OLD/"predictions.csv"):
        if r["h"] == 1 and r["tick"] < r["first_detect"]:
            cuts[key(r)].append((r["index"], r["tick"], r["a"], r["b"]))
    wires = {}
    for row in read(OLD/"look/inputs.csv"):
        name, variant, level = key(row)
        if variant != "draw0":
            continue
        n = row["n"]
        group = cuts[name, variant, level]
        assert all(group == cuts[name, f"draw{d}", level] for d in range(4))
        assert [x[0] for x in group] == list(range(1, len(group)+1))
        seed = 814000000 + 100000*n + 2*int(name.split("_")[1]) + int(level == "random")
        rng = Random(seed)
        draws = ["".join("O" if rng.random() < .7 else "W" for _ in range(n)) for _ in range(DRAWS)]
        wires[name, level] = (n, seed, group, draws)
    assert len(wires) == 64 and sum(len(x[2]) for x in wires.values()) == 666
    assert len(set(x[1] for x in wires.values())) == 64
    return wires


if __name__ == "__main__":
    OUT.mkdir(exist_ok=True)
    wires = manifest()
    rows = []
    for (name, level), (n, seed, group, draws) in wires.items():
        rows.append(dict(layout=name, level=level, seed=seed, n=n, count=len(group),
                         cases=" ".join("/".join(map(str, e)) for e in group), draws=" ".join(draws)))
    write(OUT/"inputs.csv", rows)
    print(len(rows), "wirings,", sum(not x[2] for x in wires.values()), "without conflicts")
