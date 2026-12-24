"""事后补充对照。已知接线和已知现场，前半抽样建表，后半仅查表。"""
from collections import defaultdict
from check_impact import write
from stability_stats import OUT, TRAIN, TEST, classify, counts, interval, load


def repeat():
    wires, ref, gains = load()
    matches = {k for k, xs in gains.items() if classify(xs[TRAIN]) == "benefit"}
    first = {}
    for k in sorted(matches):
        first.setdefault(k[:2], k)
    rows, totals = [], defaultdict(lambda: [0, 0])
    for w in sorted(wires):
        base = sum(ref[w][TEST])
        chosen = first.get(w)
        deltas = gains[chosen][TEST] if chosen else [0]*64
        saved = sum(deltas)
        totals[w[0]][0] += base
        totals[w[0]][1] += saved
        event = wires[w][2][chosen[2]-1] if chosen else (0, 0, 0, 0)
        rows.append(dict(layout=w[0], level=w[1], index=event[0], tick=event[1],
                         a=event[2], b=event[3], base=base, saved=saved, **counts(deltas)))
    write(OUT/"repeat_wires.csv", rows)
    base, saved = map(sum, zip(*totals.values()))
    lo, hi = interval(totals, lambda b, s: 100*s/b)
    summary = dict(wires=len(rows), matched=len(first), layouts=len(totals), runs=len(rows)*64,
                   base=base, saved=saved, pct=round(100*saved/base, 3), lo=lo, hi=hi,
                   faster_wires=sum(r["saved"] > 0 for r in rows),
                   slower_wires=sum(r["saved"] < 0 for r in rows),
                   **{f: sum(r[f] for r in rows) for f in ("win", "tie", "lose", "big_win", "big_loss")})
    write(OUT/"repeat_summary.csv", [summary])
    print(summary)


if __name__ == "__main__":
    repeat()
