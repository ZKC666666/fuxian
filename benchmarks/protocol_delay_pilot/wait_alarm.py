"""先按移动时能看到的标记发警报，再对照事件起点。固定 4 步内不重复报警。"""
from collections import Counter, defaultdict
from functools import lru_cache
from itertools import combinations
from statistics import mean
from wait_cohort import runs, segments, OUT, THRESHOLDS, interval, write

FIELDS = ("blocked", "history_or_blocked", "few", "trapped", "fixed", "same_goal",
          "waiting", "opposing", "several", "dense2", "dense4", "near", "one_descent",
          "no_descent", "not_advancing")
BITS = {name: 1 << (14-i) for i, name in enumerate(FIELDS)}


def masks():
    return {sum(BITS[f] for f in comb): "+".join(comb)
            for n in (1, 2, 3) for comb in combinations(FIELDS, n)}


def percent(x, n):
    return round(100*x/n, 3) if n else 0


def evaluate(group, rules):
    @lru_cache(None)
    def satisfied(token):
        return tuple(m for m in rules if token & m == m)

    counters = defaultdict(Counter)
    total = Counter()
    layouts = defaultdict(Counter)
    # 布局内原始计数供整体重抽。每个预警只看下一段起点，不跨路由任务。
    for k, _, n, records in runs(group):
        name = k[0]
        for d, (start, end, tokens) in records.items():
            events = {i: length for i, length in segments(tokens) if length >= 10}
            for i, length in events.items():
                for h in THRESHOLDS:
                    if length >= h:
                        total[h] += 1
                        layouts[name][h] += 1
                        if i == 0:
                            total["initial", h] += 1
            last = {}
            for i, code in enumerate(tokens[:-1]):
                if code < 0:
                    continue
                active = satisfied(code)
                if not active:
                    continue
                lead = next((j for j in range(1,5) if i+j in events), 0)
                for mask in active:
                    if last.get(mask, -5) + 4 >= i:
                        continue
                    last[mask] = i
                    counts = counters[mask]
                    counts["alerts"] += 1
                    counts["layout", name] += 1
                    if lead:
                        for h in THRESHOLDS:
                            if events[i+lead] >= h:
                                counts[h] += 1
                                counts[h, name] += 1
                                counts[h, lead] += 1
    return counters, total, layouts


def score(counts, total, h):
    return 2*counts[h]/(counts["alerts"]+total[h])


def select():
    rules = masks()
    candidates, total, _ = evaluate("look", rules)
    valid = [m for m, x in candidates.items() if x["alerts"] >= 50 and
             sum(isinstance(k, tuple) and k[0] == "layout" for k in x) >= 6]
    best = min(valid, key=lambda m: (-score(candidates[m], total, 10), m.bit_count(), rules[m]))
    details = candidates[best]
    body = f'{best} {rules[best]} {len(valid)} {details["alerts"]} {details[10]} {total[10]}\n'
    path = OUT/"alarm_rule.txt"
    if path.exists():
        assert path.read_text() == body
    else:
        path.write_text(body, encoding="ascii")
    print("locked:", body)


def validate():
    locked = int((OUT/"alarm_rule.txt").read_text().split()[0])
    rules = {m: masks()[m] for m in (locked, BITS["dense2"], BITS["blocked"])}
    counters, total, layouts = evaluate("unseen26", rules)
    rows = []
    for mask, rule in rules.items():
        c = counters[mask]
        for h in THRESHOLDS:
            counts = {k: [v[h], c[h,k], c["layout",k]] for k,v in layouts.items()}
            p_lo, p_hi = interval(counts, lambda n,x,a: 100*x/a if a else None)
            r_lo, r_hi = interval(counts, lambda n,x,a: 100*x/n if n else None)
            rows.append(dict(rule=rule,h=h,events=total[h],initial=total["initial",h],
                alerts=c["alerts"],hit=c[h],false_alerts=c["alerts"]-c[h],
                precision=percent(c[h],c["alerts"]),recall=percent(c[h],total[h]),
                f1=round(score(c,total,h),4),p_lo=p_lo,p_hi=p_hi,r_lo=r_lo,r_hi=r_hi,
                lead1=c[h,1],lead2=c[h,2],lead3=c[h,3],lead4=c[h,4],
                recall2plus=percent(c[h]-c[h,1],total[h])))
    write(OUT/"alarms.csv", rows)


if __name__ == "__main__":
    import sys
    {"select": select, "validate": validate}[sys.argv[1]]()
