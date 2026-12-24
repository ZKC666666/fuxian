"""只用决策时刻可投影的代价。选择后将规则固定成文本。"""
from itertools import product
from check_impact import read, write
from stability_screen import wilson
from freeze_stability import OUT as OLD, ROOT
from check_site_replay import ports
from verify_lookahead import check

OUT = ROOT/"mechanism_results"


def key(r):
    return r["layout"], r["level"], r["index"]


def accepts(rule, signal):
    depth, threshold, extra = rule
    tests = dict(any=True, own=signal["own"] >= 0, peak=signal["peak"] >= 0,
                 spread=signal["helped"] >= 2, wait=signal["wait"] > 0)
    return signal["h"] == depth and signal["third"] >= threshold and tests[extra]


def lock():
    flags = list(read(OUT/"look_signals.csv"))
    labels = {key(r): r for r in read(OLD/"categories.csv")}
    assert len(flags) == len(labels)*2 == 1332
    for h in (4, 8):
        assert {key(r) for r in flags if r["h"] == h} == labels.keys()
    assert all(all(r[f] == labels[key(r)][f] for f in ("tick", "a", "b")) for r in flags)
    alternatives = []
    for rule in product((4, 8), (1, 2, 4, 8), ("any", "own", "peak", "spread", "wait")):
        found = [labels[key(r)] for r in flags if accepts(rule, r)]
        sites = len({x["layout"] for x in found})
        if len(found) < 24 or sites < 6:
            continue
        hits = sum(x["category"] == "benefit" for x in found)
        alternatives.append(dict(h=rule[0], threshold=rule[1], extra=rule[2], cases=len(found),
                                 layouts=sites, hits=hits, perfect=sum(x["win"] == 128 for x in found),
                                 losses=sum(x["category"] == "loss" for x in found),
                                 score=wilson(hits, len(found))))
    alternatives.sort(key=lambda x: (-x["score"], x["h"], x["threshold"], x["extra"]))
    write(OUT/"rules.csv", alternatives)
    best = alternatives[0]
    print("eligible rules", len(alternatives), best)
    text = f'{best["h"]} {best["threshold"]} {best["extra"]}\n'
    file = OUT/"rule.txt"
    if file.exists():
        assert file.read_text() == text
    else:
        file.write_text(text, encoding="ascii")


def verify_layouts():
    previous = check()
    known = {frozenset(ports(r).values()) for r in previous.values()}
    for path in ROOT.glob("*results/**/inputs.csv"):
        if OUT in path.parents:
            continue
        for row in read(path):
            if "ports" in row and "source_0_a=" in str(row["ports"]):
                known.add(frozenset(ports(row).values()))
    layouts, wires = {}, {}
    for row in read(OUT/"unseen26/inputs.csv"):
        site = frozenset(ports(row).values())
        assert site not in known and len(site) == 2*row["n"]
        assert layouts.setdefault(site, row["layout"]) == row["layout"]
        assert wires.setdefault((row["layout"], row["level"]), row["ports"]) == row["ports"]
    assert len(layouts) == len(set(layouts.values())) == 32 and len(wires) == 64
    print("32 distinct new layouts vs", len(known), "previous input geometries")
    return wires


if __name__ == "__main__":
    lock()
    verify_layouts()
