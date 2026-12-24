"""逐项核对离线换序与在线预演，并按布局配对汇总。"""
from collections import Counter, defaultdict
from math import ceil
from statistics import mean

from check_impact import read, write
from check_site_replay import key
from check_swap import compare
from verify_lookahead import check, FOLDER

DEPTHS = (1, 2, 4, 8, 16)
BUDGET = 250000


def numbers(field):
    return list(map(int, str(field).split()))


def pct(num, den):
    return round(100 * num / den, 3) if den else ""


def preferences(data):
    decisive = [(gain, p) for gain, p in data if gain != 0]
    explicit = [(gain, p) for gain, p in decisive if p]
    positive = sum(g > 0 for g, p in decisive)
    negative = len(decisive) - positive
    hit = sum(g > 0 and p > 0 for g, p in decisive)
    keep = sum(g < 0 and p <= 0 for g, p in decisive)
    return dict(
        total=len(data), beneficial=positive, harmful=negative, equal=len(data)-len(decisive),
        forecast_swap=sum(p > 0 for g, p in data), forecast_tie=sum(p == 0 for g, p in data),
        coverage=pct(len(explicit), len(decisive)),
        strict_accuracy=pct(sum(g*p > 0 for g, p in explicit), len(explicit)),
        accuracy=pct(hit+keep, len(decisive)), balanced=round(50*(hit/positive + keep/negative), 3),
        swap_hits=hit, swap_harm=negative-keep, large_hits=sum(g >= 10 and p > 0 for g, p in data),
        large_harm=sum(g <= -10 and p > 0 for g, p in data),
        large_possible=sum(g >= 10 for g, p in data), large_risks=sum(g <= -10 for g, p in data))


def load():
    inputs = check()
    base = {key(r): r for r in read(FOLDER/"look/baseline.csv")}
    assert base.keys() == inputs.keys() and len(base) == 256
    events = {}
    for e in read(FOLDER/"look/events.csv"):
        k = key(e)
        assert 1 <= e["tick"] <= 20 and max(e["a"], e["b"]) <= 2*base[k]["n"]
        assert (k, e["index"]) not in events
        events[k, e["index"]] = e
    expected = {(k, i+1) for k, r in base.items() for i in range(r["choices"])}
    assert events.keys() == expected
    assert all(0 < r["finish"] <= 500 for r in [*base.values(), *events.values()])
    predictions = {}
    before = defaultdict(list)
    for r in read(FOLDER/"predictions.csv"):
        k, i, h = key(r), r["index"], r["h"]
        e = events[k, i]
        assert all(r[f] == e[f] for f in ("tick", "a", "b"))
        a, b = (r["rmax"], r["rsum"]), (r["smax"], r["ssum"])
        assert (k, i, h) not in predictions and h in DEPTHS
        predictions[k, i, h] = (a > b) - (a < b)
        if r["tick"] < r["first_detect"]:
            before[k].append((i, h, r["tick"], r["a"], r["b"], a, b))
    assert len(predictions) == len(events)*len(DEPTHS)
    for k in base:
        assert before[k] == before[k[0], "draw0", k[2]]
    print("pre-reveal checks", sum(map(len, before.values()))//5, "of", len(events))
    results = []
    for h in (0, *DEPTHS):
        data = [(base[k]["finish"]-e["finish"], predictions[k, i, h] if h else 0)
                for (k, i), e in events.items()]
        results.append(dict(h=h, **preferences(data)))
    write(FOLDER/"accuracy.csv", results)
    return base, events, predictions


def durations(seq):
    if not seq:
        return dict(count=0, avg_us="", p99_us="", over="", over_pct="")
    ordered = sorted(seq)
    expired = sum(t > BUDGET for t in seq)
    return dict(count=len(seq), avg_us=round(mean(seq)/1000, 3),
                p99_us=ordered[ceil(.99*len(seq))-1]/1000, over=expired, over_pct=pct(expired, len(seq)))


def evaluate(base, events, predictions):
    seen, choices = set(), {}
    samples = defaultdict(list)
    for row in read(FOLDER/"timed.csv"):
        k, h, rep = key(row), row["h"], row["round"]
        assert k in base and h in (0, *DEPTHS) and rep in range(3) and (k, h, rep) not in seen
        seen.add((k, h, rep))
        indices = range(1, 1+base[k]["choices"]) if h else []
        chosen = next((i for i in indices if predictions[k, i, h] > 0), 0)
        outcome = events[k, chosen] if chosen else base[k]
        assert row["chosen"] == chosen and row["finish"] == outcome["finish"]
        choices[k, h] = outcome["finish"]
        steps, ticks, costs = map(numbers, (row["cycles_ns"], row["ticks"], row["preview_ns"]))
        assert len(steps) == row["finish"] and len(costs) == len(ticks)
        assert ticks == [events[k, i]["tick"] for i in indices if not chosen or i <= chosen]
        work = Counter()
        for t, cost in zip(ticks, costs):
            work[t] += cost
            assert 0 < work[t] <= steps[t-1]
        for label in (rep, "all"):
            samples[h, label, "full"].extend(steps)
            samples[h, label, "trigger"].extend(steps[t-1] for t in work)
            samples[h, label, "pair"].extend(costs)
    assert len(seen) == 256*6*3
    write(FOLDER/"timing_summary.csv", [dict(h=h, rep=rep, kind=kind, **durations(v))
                                       for (h, rep, kind), v in samples.items()])
    for k in base:
        choices[k, "first"] = events.get((k, 1), base[k])["finish"]
    results = []
    for ref in (0, 1, "first"):
        for h in (0, "first", *DEPTHS):
            if h == ref and h != 0:
                continue
            pairs = [(k, choices[k, ref], choices[k, h]) for k in base]
            results.append(dict(ref=ref, h=h, total=sum(b for k, a, b in pairs),
                                switched=sum(1 for k in base if h and any(
                                    h == "first" or predictions[k, i, h] > 0
                                    for i in range(1, 1+base[k]["choices"]))),
                                **compare(pairs, "look")))
    write(FOLDER/"outcomes.csv", results)
    print("checked", len(seen), "timed runs and all choices")


if __name__ == "__main__":
    evaluate(*load())
