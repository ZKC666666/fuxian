"""读取成对的完整实验结果，按物理布局做分层重抽。"""
from collections import Counter, defaultdict
from random import Random
from statistics import mean

from check_impact import read, write
from freeze_stability import manifest, OUT, DRAWS

CLASSES = ("benefit", "loss", "sensitive", "neutral", "unclear", "timeout")
TRAIN = slice(0, 64)
TEST = slice(64, 128)


def training(k):
    return int(k[0].split("_")[1]) < 30008


def load():
    wires = manifest()
    entries = list(read(OUT/"inputs.csv"))
    assert len(entries) == len(wires) == 64
    for row, (w, (n, seed, events, draws)) in zip(entries, wires.items()):
        assert (row["layout"], row["level"], row["n"], row["seed"]) == (*w, n, seed)
        assert row["count"] == len(events) and row["draws"].split() == draws
        assert [tuple(map(int, s.split("/"))) for s in row["cases"].split()] == events
    ref = {w: [None]*DRAWS for w in wires}
    gains = {(*w, e[0]): [None]*DRAWS for w, (_, _, group, _) in wires.items() for e in group}
    observed = set()
    for part in range(8):
        for r in read(OUT/f"runs_{part}.csv"):
            w, i = (r["layout"], r["level"]), r["draw"]
            assert 0 <= i < DRAWS and i % 8 == part and (w, i) not in observed
            observed.add((w, i))
            base = ref[w][i] = r["base"]
            alts = list(map(int, str(r["swaps"]).split()))
            assert len(alts) == len(wires[w][2])
            assert all(0 < t <= 500 or t == -1 for t in [base, *alts])
            for index, alt in enumerate(alts, 1):
                gains[(*w, index)][i] = base-alt if min(base, alt) > 0 else None
    assert len(observed) == len(wires)*DRAWS and len(gains) == 666
    print("verified", len(observed), "baseline simulations,", len(gains)*DRAWS, "paired interventions")
    return wires, ref, gains


def classify(values, minimum=2/3):
    if None in values:
        return "timeout"
    count = len(values)
    faster = sum(x > 0 for x in values)
    slower = sum(x < 0 for x in values)
    if faster >= count*minimum and slower*8 <= count and sum(values) > 0:
        return "benefit"
    if slower >= count*minimum and faster*8 <= count and sum(values) < 0:
        return "loss"
    if min(faster, slower)*5 >= count:
        return "sensitive"
    if (count - faster - slower)*3 >= count*2:
        return "neutral"
    return "unclear"


def interval(layouts, statistic):
    # 一套布局的两种接线、全部冲突、所有分支一起重抽。
    strata = defaultdict(list)
    for name, values in sorted(layouts.items()):
        strata[name.split("_")[0]].append(values)
    rng = Random(418021)
    results = []
    for _ in range(5000):
        sample = [x for group in strata.values() for x in rng.choices(group, k=len(group))]
        estimate = statistic(*map(sum, zip(*sample)))
        if estimate is not None:
            results.append(estimate)
    results.sort()
    if not results:
        return "", ""
    return tuple(round(results[int((len(results)-1)*q)], 3) for q in (.025, .975))


def counts(xs):
    valid = [v for v in xs if v is not None]
    return dict(win=sum(v > 0 for v in valid), tie=valid.count(0), lose=sum(v < 0 for v in valid),
                mean_gain=round(mean(valid), 5) if valid else "", timeouts=len(xs)-len(valid),
                big_win=sum(v >= 10 for v in valid), big_loss=sum(v <= -10 for v in valid))


def summarize(wires, gains):
    report, cross = [], Counter()
    for (layout, level, idx), xs in gains.items():
        _, t, a, b = wires[layout, level][2][idx-1]
        first, last = classify(xs[TRAIN]), classify(xs[TEST])
        cross[first, last] += 1
        report.append(dict(layout=layout, level=level, index=idx, tick=t, a=a, b=b,
                           category=classify(xs), first=first, last=last, **counts(xs)))
    write(OUT/"categories.csv", report)
    write(OUT/"replication.csv", [dict(first=f, **{g: cross[f, g] for g in CLASSES}) for f in CLASSES])
    rows = []
    for cutoff in (2/3, .60, .75):
        groups = {k: classify(xs, cutoff) for k, xs in gains.items()}
        for label in CLASSES:
            layouts = defaultdict(lambda: [0, 0])
            members = []
            for k, category in groups.items():
                layouts[k[0]][0] += int(category == label)
                layouts[k[0]][1] += 1
                if category == label:
                    members.extend(gains[k])
            size = len(members)//DRAWS
            lo, hi = interval(layouts, lambda a, b: 100*a/b) if cutoff == 2/3 else ("", "")
            rows.append(dict(minimum=round(cutoff, 5), category=label, cases=size,
                             pct=round(100*size/len(gains), 3), lo=lo, hi=hi, **counts(members)))
    write(OUT/"summary.csv", rows)
    print("sign reversals", sum(r["win"] > 0 and r["lose"] > 0 for r in report),
          "unchanged labels", sum(r["first"] == r["last"] for r in report))
    print("timeouts", sum(r["timeouts"] for r in report))
