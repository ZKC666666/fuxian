"""事后分解判断偏差。实际到齐时间只在这里读取，不反馈给预演。"""
from collections import defaultdict
from check_impact import read, write
from check_site_replay import key
from summarize_lookahead import DEPTHS, FOLDER, numbers, pct, durations


def matched_times():
    """在同一份输入、同一轮、同一拍上比较，避免早期和后期负载不同。"""
    rows = list(read(FOLDER/"timed.csv"))
    controls = {(key(r), r["round"]): numbers(r["cycles_ns"]) for r in rows if not r["h"]}
    matched = defaultdict(list)
    for r in rows:
        if r["h"]:
            control = controls[key(r), r["round"]]
            active = numbers(r["cycles_ns"])
            for tick in sorted(set(numbers(r["ticks"]))):
                matched[r["h"]].append((control[tick-1], active[tick-1]))
    report = []
    for h in DEPTHS:
        ref, test = zip(*matched[h])
        for name, times in (("R", ref), ("preview", test)):
            report.append(dict(h=h, policy=name, **durations(times)))
    write(FOLDER/"matched_times.csv", report)


def ready_total(row, n):
    times = numbers(row["arrivals"])[:2*n]
    assert len(times) == 2*n and min(times) > 0
    return sum(max(a, b) for a, b in zip(times[::2], times[1::2]))


def breakdown():
    base = {key(r): r for r in read(FOLDER/"look/baseline.csv")}
    events = {(key(e), e["index"]): e for e in read(FOLDER/"look/events.csv")}
    cases, varying = defaultdict(list), defaultdict(list)
    for r in read(FOLDER/"predictions.csv"):
        k, i, h = key(r), r["index"], r["h"]
        a, b = base[k], events[k, i]
        finish = a["finish"] - b["finish"]
        ready = ready_total(a, a["n"]) - ready_total(b, a["n"])
        forecast = r["rsum"] - r["ssum"]
        cases[h].append((r["rmax"] != r["smax"], forecast, ready, finish))
        if h == 16 and r["tick"] < r["first_detect"]:
            varying[k[0], k[2], i].append(dict(
                layout=k[0], level=k[2], index=i, variant=k[1], tick=r["tick"], a=r["a"], b=r["b"],
                cutoff=r["first_detect"], R=a["finish"], S=b["finish"], gain=finish,
                peak_delta=r["rmax"]-r["smax"], sum_delta=forecast, ready_delta=ready))
    report = []
    common = [i for i, row in enumerate(cases[1]) if row[2] and all(cases[h][i][1] for h in DEPTHS)]
    for h in DEPTHS:
        group = cases[h]
        local = [f*d for _, f, d, g in group if f*d]
        final = [d*g for _, f, d, g in group if d*g]
        report.append(dict(h=h, common_n=len(common),
                           common_pct=pct(sum(group[i][1]*group[i][2] > 0 for i in common), len(common)),
                           max_diff=sum(m for m, *_ in group),
                           sum_only=sum(not m and f != 0 for m, f, d, g in group),
                           local_n=len(local), local_hits=sum(x > 0 for x in local),
                           local_pct=pct(sum(x > 0 for x in local), len(local)),
                           actual_n=len(final), actual_hits=sum(x > 0 for x in final),
                           actual_pct=pct(sum(x > 0 for x in final), len(final))))
    write(FOLDER/"diagnostics.csv", report)
    flips = []
    for group in varying.values():
        assert len(group) == 4 and len({(x["tick"], x["a"], x["b"], x["peak_delta"], x["sum_delta"])
                                        for x in group}) == 1
        if min(x["gain"] for x in group) < 0 < max(x["gain"] for x in group):
            flips.extend(group)
    write(FOLDER/"reversals.csv", flips)
    print("same scene with opposite signs", len(flips)//4, "of", len(varying))


if __name__ == "__main__":
    breakdown()
    matched_times()
