"""选择简单的冲突筛选条件，再按从未参与选条件的布局和新抽样复核。"""
from collections import defaultdict
from itertools import combinations
from math import sqrt

from check_impact import write
from stability_features import collect
from stability_stats import (OUT, TRAIN, TEST, load, training, classify, counts,
                             interval, summarize)


def wilson(hits, total):
    p, z = hits/total, 1.96
    return (p + z*z/(2*total) - z*sqrt(p*(1-p)/total + z*z/(4*total**2))) / (1+z*z/total)


def choose(flags, labels):
    """只接收训练现场的状态特征及其前 64 轮标签。"""
    assert flags.keys() == labels.keys() and all(training(k) for k in flags)
    if "benefit" not in labels.values():
        return (), 0
    fields = sorted(next(iter(flags.values())))
    options = []
    for width in (1, 2):
        for rule in combinations(fields, width):
            found = [k for k in flags if all(flags[k][f] for f in rule)]
            if len(found) < 24 or len({k[0] for k in found}) < 6:
                continue
            hits = sum(labels[k] == "benefit" for k in found)
            options.append((-wilson(hits, len(found)), width, rule))
    return min(options)[2], len(options)


def fraction(num, den):
    return round(100*num/den, 3) if den else ""


def metrics(group, flags, xs, rule):
    target = {k for k in xs if classify(xs[k]) == "benefit"}
    found = {k for k in xs if all(flags[k][f] for f in rule)}
    hits = found & target
    missing = set(xs) - found
    values = [v for k in found for v in xs[k]]
    return dict(group=group, criterion=" & ".join(rule) or "all", total=len(xs),
                positive=len(target), selected=len(found), hits=len(hits),
                precision=fraction(len(hits), len(found)), recall=fraction(len(hits), len(target)),
                prevalence=fraction(len(target), len(xs)),
                missed_precision=fraction(len(target-hits), len(missing)),
                among_benefit=fraction(len(hits), len(target)),
                among_others=fraction(len(found-hits), len(xs)-len(target)),
                loss=sum(classify(xs[k]) == "loss" for k in found),
                sensitive=sum(classify(xs[k]) == "sensitive" for k in found), **counts(values))


def validate(flags, gains, rule):
    xs = {k: v[TEST] for k, v in gains.items() if not training(k)}
    layouts = defaultdict(lambda: [0]*6)
    for k, values in xs.items():
        positive = classify(values) == "benefit"
        found = all(flags[k][f] for f in rule)
        tot = layouts[k[0]]
        tot[0] += positive
        tot[1] += 1
        if found:
            tot[2] += positive
            tot[3] += 1
            tot[4] += sum(values)
            tot[5] += len(values)
    lo, hi = interval(layouts, lambda a, n, hits, selected, gain, draws:
                      100*(hits/selected - a/n) if selected else None)
    lower, upper = interval(layouts, lambda a, n, hits, selected, gain, draws:
                            gain/draws if draws else None)
    print("held precision lift (percentage points)", lo, hi, "mean gain CI", lower, upper)
    return dict(precision_lift_lo=lo, precision_lift_hi=hi, mean_lo=lower, mean_hi=upper)


def replay(flags, ref, gains, rule):
    """只复用同一接线上首次命中的完整回放。不同冲突的收益不能累计。"""
    first = {}
    for k in sorted(flags):
        if not training(k) and all(flags[k][f] for f in rule):
            first.setdefault(k[:2], k)
    rows, layouts = [], defaultdict(lambda: [0, 0])
    for w in sorted(ref):
        if training(w):
            continue
        gains_here = gains[first[w]][TEST] if w in first else [0]*64
        assert None not in gains_here and min(ref[w][TEST]) > 0
        base, saved = sum(ref[w][TEST]), sum(gains_here)
        layouts[w[0]][0] += base
        layouts[w[0]][1] += saved
        rows.append(dict(layout=w[0], level=w[1], index=first[w][2] if w in first else 0,
                         base=base, saved=saved, **counts(gains_here)))
    write(OUT/"first_match.csv", rows)
    lo, hi = interval(layouts, lambda base, saved: 100*saved/base)
    base, saved = map(sum, zip(*layouts.values()))
    return dict(matched_wires=len(first), wires=len(rows), runs=len(rows)*64, base=base, saved=saved,
                pct=fraction(saved, base), lo=lo, hi=hi,
                **{f: sum(r[f] for r in rows) for f in ("win", "tie", "lose", "big_win", "big_loss")})


def run():
    wires, ref, gains = load()
    flags = collect(wires)
    assert gains.keys() == flags.keys()
    train = {k: v[TRAIN] for k, v in gains.items() if training(k)}
    rule, options = choose({k: flags[k] for k in train}, {k: classify(v) for k, v in train.items()})
    print("selected on training only", rule, options)
    write(OUT/"features.csv", [dict(layout=k[0], level=k[1], index=k[2], **v) for k,v in flags.items()])
    summarize(wires, gains)
    if any(None in xs for xs in gains.values()) or any(-1 in xs for xs in ref.values()):
        raise ValueError("Report timeouts before making paired comparisons")
    held = {k: v[TEST] for k, v in gains.items() if not training(k)}
    groups = dict(train=train, held=held, full=gains)
    criteria = [(), rule] if rule else [()]
    checks = [metrics(name, flags, data, r) for name, data in groups.items() for r in criteria]
    write(OUT/"screen.csv", checks)
    fields = sorted(next(iter(flags.values())))
    write(OUT/"traits.csv", [metrics(name, flags, data, (f,))
                             for name, data in groups.items() for f in fields])
    if rule:
        write(OUT/"validation.csv", [dict(rule=" & ".join(rule), candidates=options,
                                          **validate(flags, gains, rule), **replay(flags, ref, gains, rule))])


if __name__ == "__main__":
    run()
