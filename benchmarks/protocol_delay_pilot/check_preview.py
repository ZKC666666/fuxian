"""检查六组输入一致性、首轮候选和正反两轮结果。"""
from collections import defaultdict
from pathlib import Path
import sys

from check_impact import read, write
from check_site_replay import key, ports
from site_audit import cost, distance, grid

ROOT = Path(__file__).resolve().parents[2]
METHODS = "ABCDEF"


def audit_inputs(folder):
    cases = list(read(folder / "inputs.csv"))
    current = {key(r): r for r in cases}
    assert len(current) == len(cases) == 896
    original = list(read(ROOT / "site_results" / "inputs.csv"))
    assert len(original) == 704 and all(current[key(r)] == r for r in original)
    physical, outcomes, pairings = {}, {}, {}
    for r in cases:
        name, draw, level = key(r)
        n = r["n"]
        occupied = frozenset(ports(r).values())
        assert len(occupied) == 2*n
        assert physical.setdefault(name, occupied) == occupied
        assert outcomes.setdefault((name, draw), r["outcomes"]) == r["outcomes"]
        assert pairings.setdefault((name, level), r["ports"]) == r["ports"]
    assert len(physical) == len(set(physical.values())) == 192
    assert len(pairings) == 448
    for name in physical:
        assert outcomes[name, "draw0"] != outcomes[name, "draw1"]
    return current


def congestion(pair, center, other):
    count = 0
    for (x, y), dx in zip(pair, (-1, 1)):
        a, b = center[0]+dx, center[1]
        count += sum(min(x,a)-1 <= u <= max(x,a)+1 and min(y,b)-1 <= v <= max(y,b)+1
                     for u, v in other)
    return count


def audit_wave(case, method, wave):
    """首轮液滴都在边界。独立重建每次尚未预留的工位。"""
    n = case["n"]
    edge = 29 if n <= 12 else 59
    free = grid(edge+1).copy()
    sources = ports(case)
    for i, selected in enumerate(wave):
        pair = [sources[f"dispense_{s}_{i}" if n == 12 else f"source_{i}_{s}"] for s in "ab"]
        other = set(sources.values()).difference(pair)
        def center_error(m):
            x, y = free[m]
            return (2*x-pair[0][0]-pair[1][0])**2 + (2*y-pair[0][1]-pair[1][1])**2

        def rank(m):
            p = free[m]
            slow = cost(p, pair)
            score = 10*slow
            if method == "C":
                waste = distance(p, (0,edge))
                score += waste+1 if n == 12 else 7*distance(p,(edge,0))+3*waste
            if method == "D":
                score += 10*congestion(pair,p,other)
            return score, slow, center_error(m), m

        nearest = min(free, key=lambda m: (center_error(m), m))
        others = sorted(set(free)-{nearest}, key=lambda m: (cost(free[m],pair),center_error(m),m))
        shortlist = [nearest] + others[:3]
        assert selected in shortlist, (key(case), method, i, selected, shortlist)
        if method in "ABCD":
            expected = nearest if method == "A" else min(shortlist, key=rank)
            assert selected == expected, (key(case), method, i, selected, expected)
        del free[selected]


def audit_scores(folder, runs):
    counts = defaultdict(list)
    for r in read(folder / "scores.csv"):
        method = r["method"]
        losses = {int(m):int(score) for m,score in
                  (entry.split("=") for entry in r["losses"].split())}
        assert 1 <= len(losses) <= 4 and min(losses.values()) >= 0
        assert r["chosen"] in losses and r["simple"] in losses
        counts[key(r),method].append((r, list(losses.values())))
    assert len(counts) == 2*len(runs)
    groups = defaultdict(list)
    for (k,method), decisions in counts.items():
        run = runs[k][method][0]
        assert tuple(r["chosen"] for r,_ in decisions if r["tick"]==3) == run["wave"]
        assert len(decisions) == run["decisions"]
        assert len({r["operation"] for r,_ in decisions}) == len(decisions)
        assert sum(len(v) for _,v in decisions) == run["previews"]
        assert sum(x>0 for _,v in decisions for x in v) == run["positive"]
        for r,v in decisions:
            groups[method,"first" if r["tick"]==3 else "retry"].append((r,v))
    rows = []
    for (method,stage), group in groups.items():
        rows.append(dict(method=method,stage=stage,decisions=len(group),
                         zero=sum(max(v)==0 for _,v in group),
                         equal_positive=sum(min(v)==max(v)>0 for _,v in group),
                         spread=sum(min(v)!=max(v) for _,v in group),
                         changed=sum(r["chosen"]!=r["simple"] for r,_ in group)))
    write(folder/"signals.csv", rows)


def validate(folder):
    inputs = audit_inputs(folder)
    runs = defaultdict(dict)
    waves = {}
    for r in read(folder / "runs.csv"):
        k, method = key(r), r["method"]
        case = inputs[k]
        assert case["n"] == r["n"] and method in METHODS
        if method == "A":
            assert r["finish"] == case["base"]
            assert all(r[f] == case[f] for f in ("commands","waits"))
        first = tuple(map(int, r.pop("first").split()))
        assert first[::2] == first[1::2] and len(first) == 2*r["n"]
        r["wave"] = first[::2]
        group = r["layout"], r["level"], method
        if group not in waves:
            audit_wave(case, method, r["wave"])
        assert waves.setdefault(group, r["wave"]) == r["wave"]
        if method != "A" and r["finish"] > 0:
            assert r["decisions"] == r["n"] + case["outcomes"].count("F")
        assert (r["previews"] > 0) == (method in "EF")
        cycles = tuple(map(int, r.pop("cycle_ns").split()))
        placement = tuple(map(int, r.pop("placement_ns").split()))
        assert len(cycles) == len(placement) == (500 if r["finish"] == -1 else r["finish"])
        assert all(0 <= p <= t for p,t in zip(placement,cycles))
        repeat = r.pop("round")
        if repeat == 0:
            assert method not in runs[k]
            runs[k][method] = r, []
        result, times = runs[k][method]
        assert r == result and len(times) == repeat
        times.append((cycles,placement))
    assert inputs.keys() == runs.keys() and len(waves) == 448*6
    assert all(set(x) == set(METHODS) and all(len(t) == 2 for _,t in x.values()) for x in runs.values())
    audit_scores(folder, runs)
    print("Validated 896 cases, 192 layouts, 10752 runs, 2688 paired first waves.")
    return runs


if __name__ == "__main__":
    validate(Path(sys.argv[1]))
