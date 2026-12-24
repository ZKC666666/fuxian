"""复核干预样本、汇总逐段差异，在全新布局上验证锁定规则。"""
from collections import Counter, defaultdict
from statistics import mean, median
from check_impact import read, write
from mechanism_rule import key, accepts, verify_layouts, OUT
from stability_stats import interval, classify, counts


def diagnose():
    data = list(read(OUT/"decomposition.csv"))
    sites = list(read(OUT/"sites.csv"))
    groups = {"perfect": [r for r in data if r["perfect"]],
              "benefit": [r for r in data if r["category"] == "benefit"]}
    for name in ("benefit", "loss", "sensitive", "neutral", "unclear"):
        groups["matched_"+name] = [r for r in data if r["category"] == name and r["draw"]%16 == 0]
    assert len(groups["perfect"]) == 29*128 and len(groups["benefit"]) == 93*128
    report = []
    for name, rows in groups.items():
        row = dict(group=name, sites=len({key(x) for x in rows}), trials=len(rows),
                   wins=sum(x["gain"] > 0 for x in rows), ties=sum(x["ties"] > 1 for x in rows),
                   earlier=sum(x["ready"] > 0 for x in rows), third=sum(x["third"] for x in rows),
                   chain=sum(x["hops"] > 0 for x in rows),
                   indirect=sum(x["third"] and x["hops"] > 0 for x in rows),
                   neither=sum(max(x["a_gain"], x["b_gain"]) <= 0 for x in rows),
                   prior=sum(0 < x["first_leader"] < x["cutoff"] for x in rows),
                   replaced=sum(x["residual"] > 0 for x in rows),
                   changed_other=sum(x["changed"] > 0 for x in rows))
        for f in ("third_total", "third_peak", "early_wait"):
            row[f+"_positive"] = sum(x[f] > 0 for x in rows)
        for f in ("gain", "third_total", "third_peak", "early_wait",
                  "idle", "motion", "partner", "ready", "mix_gap", "to_detect", "detect_gap",
                  "end_move", "end_wait", "residual", "changed", "linked_jobs"):
            row[f] = round(mean(x[f] for x in rows), 4)
        report.append(row)
    write(OUT/"summary.csv", report)
    for name in ("perfect", "benefit"):
        subset = [x for x in sites if x["perfect"] or (name == "benefit" and x["category"] == name)]
        print(name, len(subset), "sites with all / majority")
        for f in ("third_count", "modal_count", "ready_earlier", "neither", "chains", "before_detect"):
            print(f, sum(x[f] == 128 for x in subset), sum(x[f] > 64 for x in subset))


def assess():
    wires = verify_layouts()
    h, limit, extra = (OUT/"rule.txt").read_text().split()
    rule = (int(h), int(limit), extra)
    signals = defaultdict(list)
    for r in read(OUT/"unseen26_signals.csv"):
        if r["h"] == rule[0]:
            w = key(r)[:2]
            assert w in wires and r["index"] == len(signals[w])+1
            signals[w].append(r)
    seen, gains = set(), defaultdict(list)
    comparisons = defaultdict(list)
    for part in range(6):
        for r in read(OUT/f"validation_{part}.csv"):
            w, d = (r["layout"], r["level"]), r["draw"]
            assert w in wires and d in range(32) and (w, d) not in seen
            seen.add((w, d))
            assert len(r["outcomes"]) == int(w[0][3:5]) and set(r["outcomes"]) <= {"W", "O"}
            base = r["base"]
            alts = list(map(int, str(r["swaps"]).split()))
            assert len(alts) == len(signals[w]) and all(0 < x <= 500 for x in [base, *alts])
            for event, alt in zip(signals[w], alts):
                gains[key(event)].append(base-alt)
            choice = next((s["index"] for s in signals[w] if accepts(rule, s)), 0)
            for kind, i in (("rule", choice), ("first", int(bool(alts)))):
                comparisons[kind].append((w, i, base, base-alts[i-1] if i else 0))
    assert len(seen) == 2048 and all(len(xs) == 32 for xs in gains.values())
    cases = [dict(**s, selected=int(accepts(rule, s)), category=classify(gains[key(s)]),
                  **counts(gains[key(s)])) for w in sorted(wires) for s in signals[w]]
    write(OUT/"new_cases.csv", cases)
    for chosen in (False, True):
        group = [x for x in cases if not chosen or x["selected"]]
        print("selected" if chosen else "all", len(group), Counter(x["category"] for x in group),
              "mean", mean(v for x in group for v in gains[key(x)]))
    report = []
    for kind, items in comparisons.items():
        budgets = defaultdict(lambda: [0, 0])
        for w, _, base, saved in items:
            budgets[w[0]][0] += base
            budgets[w[0]][1] += saved
        lo, hi = interval(budgets, lambda base, saved: 100*saved/base)
        base, saved = map(sum, zip(*budgets.values()))
        report.append(dict(kind=kind, wires=sum(i > 0 for _, i, _, _ in items)//32, base=base,
                           cost=base-saved, saved=saved, pct=round(100*saved/base, 4), lo=lo, hi=hi,
                           **counts([x[3] for x in items])))
    write(OUT/"outcomes.csv", report)
    paired = defaultdict(lambda: [0, 0])
    for rule_row, direct in zip(comparisons["rule"], comparisons["first"]):
        assert rule_row[0] == direct[0] and rule_row[2] == direct[2]
        totals = paired[rule_row[0][0]]
        totals[0] += direct[2] - direct[3]
        totals[1] += rule_row[3] - direct[3]
    print("vs first", sum(t[1] for t in paired.values()), interval(paired, lambda b, s: 100*s/b))
    lift = defaultdict(lambda: [0]*4)
    for x in cases:
        t = lift[x["layout"]]
        t[0] += x["category"] == "benefit"
        t[1] += 1
        t[2] += x["selected"] and x["category"] == "benefit"
        t[3] += x["selected"]
    print("precision lift", interval(lift, lambda a, n, h, m: 100*(h/m-a/n) if m else None))


if __name__ == "__main__":
    diagnose()
    assess()
