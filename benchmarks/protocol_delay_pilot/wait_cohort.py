"""连续等待的统计单位是单次执行中的单次路由，索引均为从 1 开始的控制步。"""
import csv
import gzip
from collections import Counter, defaultdict
from itertools import groupby
from statistics import mean
from check_impact import read, write
from check_site_replay import ROOT
from stability_stats import load, interval
from order_effects import task

OUT = ROOT/"long_wait_results"
THRESHOLDS = (10, 20, 30)


def runs(group):
    if group == "look":
        wires, base, _ = load()
        expected = {(*w, d): (t, wires[w][3][d]) for w, steps in base.items()
                    for d, t in enumerate(steps) if d % 16 == 0}
    else:
        expected = {(r["layout"], r["level"], r["draw"]): (r["base"], r["outcomes"])
                    for i in range(6) for r in read(ROOT/"mechanism_results"/f"validation_{i}.csv")}
    assert len(expected) == (512 if group == "look" else 2048)
    for part in range(4):
        path = OUT/f"{group}_{part}.csv"
        packed = path.with_suffix(".csv.gz")
        if path.exists():
            raw = path.read_bytes()
            packed.write_bytes(gzip.compress(raw, compresslevel=5, mtime=0))
            assert gzip.decompress(packed.read_bytes()) == raw
        with gzip.open(packed, "rt", encoding="ascii", newline="") as stream:
            def key(r):
                return r["layout"], r["level"], int(r["draw"])
            for k, records in groupby(csv.DictReader(stream), key):
                finish, outcomes = expected.pop(k)
                n = len(outcomes)
                rows = {}
                for row in records:
                    assert (int(row["finish"]), row["outcomes"]) == (finish, outcomes)
                    d = int(row["id"])
                    start, end = int(row["issued"]), int(row["arrival"])
                    codes = list(map(int, row["tokens"].split()))
                    assert d not in rows and 0 < start <= end <= finish
                    assert (end-start+1 == len(codes) and codes[-1] >= 0) or (not codes and start == end)
                    rows[d] = (start, end, codes)
                assert set(rows) == set(range(1, 4*n+1))
                assert max(rows[d][1] for d in range(3*n+1, 4*n+1)) == finish-1
                yield k, finish, n, rows
    assert not expected


def segments(codes):
    begin = None
    for i, code in enumerate(codes):
        if code < 0 and begin is None:
            begin = i
        if code >= 0 and begin is not None:
            yield begin, i-begin
            begin = None
    if begin is not None:
        yield begin, len(codes)-begin


def diagnostic(code):
    assert code < 0
    value = -code
    return (value//1000000, value//100000 % 10, value//1000 % 100,
            value//100 % 10-1, value % 100-1)


def get_code(rows, d, tick):
    start, _, codes = rows[d]
    return codes[tick-start] if start <= tick < start+len(codes) else 0


def evidence(rows, d, t):
    reason, legal, state, search, blocker = diagnostic(get_code(rows, d, t))
    assert reason in range(1, 6) and legal <= 4 and state <= 15
    # 一条边表示所有下降方向只被同一个位置占用者挡住。队列和不在途者另外计。
    chain = [d]
    while True:
        code = get_code(rows, chain[-1], t)
        if code >= 0:
            break
        why, _, flags, _, other = diagnostic(code)
        if why != 2 or flags & 3 or other <= 0:
            break
        chain.append(other)
        if other in chain[:-1]:
            break
    cycle = chain[-1] in chain[:-1]
    return dict(current=reason == 2, history=reason == 3, simultaneous=reason == 4,
                no_descent=reason == 1, other=reason == 5, no_move=legal == 0,
                fixed=reason == 2 and bool(state & 1), queue=reason == 2 and bool(state & 2),
                stopped=reason == 2 and bool(state & 4), opposing=reason == 2 and bool(state & 8),
                mixed=reason == 2 and blocker == -1, single=reason == 2 and blocker > 0,
                mutual=cycle and len(chain) == 3, cycle=cycle, chain=len(chain)>=3,
                search_fail=search < 0, search_found=search > 0)


def profile(rows, d, start, size):
    checks = [evidence(rows, d, t) for t in range(start, start+size)]
    codes = [diagnostic(get_code(rows, d, t)) for t in range(start, start+size)]
    ids = [b if r == 2 and b > 0 else 0 for r, _, _, _, b in codes]
    longest, peer = max((len(list(g)) if b else 0, b) for b, g in groupby(ids))
    return dict(primary=peer, consecutive=longest, first_reason=codes[0][0],
                **{name: sum(x[name] for x in checks) for name in checks[0]})


def summary(group):
    events, scenarios = [], []
    droplet_count = nonempty = 0
    for k, finish, n, rows in runs(group):
        common = dict(layout=k[0], level=k[1], draw=k[2], finish=finish)
        longest, idle = 0, 0
        droplet_count += len(rows)
        nonempty += sum(bool(x[2]) for x in rows.values())
        for d, (issued, end, codes) in rows.items():
            idle += sum(x < 0 for x in codes)
            j = task(d, n)
            for offset, size in segments(codes):
                longest = max(longest, size)
                if size < 10:
                    continue
                events.append(dict(**common, drop=d, stage="input" if d <= 2*n else
                                   "detect" if d <= 3*n else "end", job=j+1, start=issued+offset,
                                   length=size, last=int(rows[3*n+1+j][1] == finish-1),
                                   leader=int(d<=2*n and end>=rows[1+((d-1)^1)][1]),
                                   **profile(rows,d,issued+offset,size)))
        scenarios.append(dict(**common, n=n, longest=longest, idle=idle))
    write(OUT/f"{group}_events.csv", events)
    write(OUT/f"{group}_runs.csv", scenarios)
    report = []
    for h in THRESHOLDS:
        selected = [e for e in events if e["length"] >= h]
        ids = lambda r: (r["layout"],r["level"],r["draw"])
        positive = [s for s in scenarios if s["longest"] >= h]
        negative = [s for s in scenarios if s["longest"] < h]
        assert {ids(e) for e in selected} == {ids(s) for s in positive}
        total = sum(e["length"] for e in selected)
        layout = defaultdict(lambda: [0,0,0,0])
        for s in scenarios:
            vec = layout[s["layout"]]
            i = 0 if s["longest"]>=h else 2
            vec[i] += s["finish"]
            vec[i+1] += 1
        lo, hi = interval(layout, lambda a,b,c,d: a/b-c/d if b*d else None)
        yes, no = [mean(x["finish"] for x in runs_) for runs_ in (positive, negative)]
        report.append(dict(h=h, total=droplet_count, nonempty=nonempty,
            drops=len({(*ids(e),e["drop"]) for e in selected}), episodes=len(selected),
            input=sum(e["stage"]=="input" for e in selected), terminal=sum(e["stage"]=="end" for e in selected),
            runs=len(positive), all_runs=len(scenarios), ticks=total, all_idle=sum(s["idle"] for s in scenarios),
            last_runs=len({ids(e) for e in selected if e["last"]}),
            last_input_runs=len({ids(e) for e in selected if e["last"] and e["leader"]}),
            yes=round(yes,3), no=round(no,3), gap=round(yes-no,3), lo=lo, hi=hi,
            same10=sum(x["consecutive"]>=10 for x in selected),
            all_current=sum(x["current"]==x["length"] for x in selected),
            any_search_fail=sum(x["search_fail"]>0 for x in selected),
            **{f:sum(e[f] for e in selected) for f in list(events[0])[list(events[0]).index("current"):]}))
    write(OUT/f"{group}_counts.csv", report)
    print(group, len(scenarios), "runs verified, max consecutive wait", max(s["longest"] for s in scenarios))


if __name__ == "__main__":
    summary("look")
    summary("unseen26")
