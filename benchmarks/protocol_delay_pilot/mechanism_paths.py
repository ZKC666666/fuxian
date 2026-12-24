"""从成对轨迹分解原末位任务及传播证据，逐次回查上版原始数据。"""
from collections import Counter, defaultdict
from csv import DictReader
import gzip
from itertools import groupby
from statistics import mean
from types import SimpleNamespace
from trace_effects import Route, differences
from spacing_links import obstacles, witness_text
from order_effects import task
from check_impact import read, write
from mechanism_rule import key, OLD, OUT
from stability_stats import load


def paths(part):
    path = OUT/f"paths_{part}.csv"
    packed = path.with_suffix(".csv.gz")
    if path.exists():
        raw = path.read_bytes()
        packed.write_bytes(gzip.compress(raw, compresslevel=5, mtime=0))
        assert gzip.decompress(packed.read_bytes()) == raw
    with gzip.open(packed, "rt", encoding="ascii", newline="") as stream:
        yield from DictReader(stream)


def decode(row, outcomes, expected):
    n = len(outcomes)
    routes = [Route.decode(s) for s in row["routes"].split()]
    assert len(routes) == 4*n and int(row["finish"]) == expected
    ends = routes[3*n:]
    assert max(x.arrival for x in ends)+1 == expected
    assert all(r.target == ((29, 0) if v == "O" else (0, 29)) for r, v in zip(ends, outcomes))
    last = [j for j, r in enumerate(ends) if r.arrival == expected-1]
    return SimpleNamespace(routes=routes, last=last, finish=expected,
                           cutoff=min(x.arrival for x in routes[2*n:3*n]))


def chain_info(r, s, roots, jobs, leader, n, tick):
    changes = differences(r, s)
    assert min(changes.values()) == tick and {d for d, t in changes.items() if t == tick} == roots
    chains = {d: [] for d in roots}
    others = set()
    first = 0
    for t, d in sorted((t, d) for d, t in changes.items() if d not in roots):
        if task(d, n) not in jobs:
            first = first or t
            others.add(task(d, n))
        if d > 2*n:
            continue
        links = []
        for a, b, side in ((r, s, "R"), (s, r, "S")):
            for edge in obstacles(a, b, changes, d, t):
                parent, _, _, before, *_ = edge
                if before < t and parent in chains:
                    links.append(chains[parent] + [edge+(side,)])
        if links:
            chains[d] = min(links, key=len)
    path = chains.get(leader, [])
    return dict(changed=len(others), first_other=first, first_leader=changes.get(leader, 0),
                linked_jobs=len({task(d, n) for d in chains}-jobs), hops=len(path),
                chain=" ".join(map(witness_text, path)))


def duration(run, n, j):
    left, right = run.routes[2*j:2*j+2]
    ready = max(left.arrival, right.arrival)
    mid, end = run.routes[2*n+j], run.routes[3*n+j]
    assert ready <= mid.issued <= mid.arrival <= end.issued <= end.arrival
    waits = end.path.count(".")
    return dict(ready=ready, mix_gap=mid.issued-ready, to_detect=mid.arrival-mid.issued,
                detect_gap=end.issued-mid.arrival, end_wait=waits, end_move=len(end.path)-waits)


def describe(r, s, n, item, draw):
    tick, a, b = (item[x] for x in ("tick", "a", "b"))
    jobs = {task(a, n), task(b, n)}
    j = r.last[0]
    old, new = duration(r, n, j), duration(s, n, j)
    delta = {f: old[f]-new[f] for f in old}
    leader = max((2*j+1, 2*j+2), key=lambda d: r.routes[d-1].arrival)
    x, y = r.routes[leader-1], s.routes[leader-1]
    assert x.issued == y.issued
    idle = x.path.count(".") - y.path.count(".")
    motion = len(x.path)-len(y.path)-idle
    partner = new["ready"]-y.arrival
    assert idle + motion - partner == delta["ready"]
    residual = s.finish-1-s.routes[3*n+j].arrival
    gain = r.finish-s.finish
    assert residual >= 0 and sum(delta.values()) - residual == gain
    cutoff = min(r.cutoff, s.cutoff)
    chain = chain_info(r, s, {a, b}, jobs, leader, n, tick)
    # 不选择末位任务的对照。直接比较所有第三方的输入到齐与早期等待。
    def other(run):
        times = []
        early_wait = 0
        for group in range(n):
            if group in jobs:
                continue
            pair = run.routes[2*group:2*group+2]
            times.append(max(x.arrival for x in pair))
            for x in pair:
                early_wait += x.path[max(0,tick-x.issued):max(0,tick+8-x.issued)].count(".")
        return sum(times), max(times), early_wait
    total, worst, waits = [u-v for u, v in zip(other(r), other(s))]
    return dict(layout=item["layout"], level=item["level"], index=item["index"], draw=draw,
                category=item["category"], perfect=int(item["win"] == 128), tick=tick, a=a, b=b,
                R=r.finish, S=s.finish, gain=gain, third_total=total, third_peak=worst, early_wait=waits,
                last=j+1, ties=len(r.last),
                third=int(not jobs.intersection(r.last)), other_leader=int(leader not in (a,b)),
                leader=leader, cutoff=cutoff, old_ready=old["ready"], new_ready=new["ready"],
                idle=idle, motion=motion, partner=partner, **delta, residual=residual,
                a_gain=r.routes[a-1].arrival-s.routes[a-1].arrival,
                b_gain=r.routes[b-1].arrival-s.routes[b-1].arrival, **chain)


def event_summary(rows):
    first = rows[0]
    jobs = Counter(x["last"] for x in rows)
    modal, count = min(jobs.items(), key=lambda p: (-p[1], p[0]))
    common = ("layout", "level", "index", "category", "perfect", "tick", "a", "b")
    result = {f: first[f] for f in common}
    result.update(samples=len(rows), modal_last=modal, modal_count=count,
                  third_count=sum(x["third"] for x in rows),
                  ready_earlier=sum(x["ready"] > 0 for x in rows),
                  neither=sum(max(x["a_gain"], x["b_gain"]) <= 0 for x in rows),
                  chains=sum(x["hops"] > 0 for x in rows),
                  before_detect=sum(0 < x["first_leader"] < x["cutoff"] for x in rows))
    for field in ("gain", "third_total", "third_peak", "early_wait",
                  "idle", "motion", "partner", "ready", "mix_gap", "to_detect",
                  "detect_gap", "end_wait", "end_move", "residual", "changed", "linked_jobs"):
        result[field] = round(mean(x[field] for x in rows), 5)
    return result


def run():
    wires, ref, gains = load()
    labels = {key(r): r for r in read(OLD/"categories.csv")}
    data = defaultdict(list)
    seen = set()
    for part in range(8):
        def sample(r):
            return (r["layout"], r["level"]), int(r["variant"])
        for (w, draw), rows in groupby(paths(part), sample):
            assert draw % 8 == part and (w, draw) not in seen
            seen.add((w, draw))
            n, _, group, draws = wires[w]
            origin = next(rows)
            assert origin["index"] == "0" and origin["method"] == "R"
            r = decode(origin, draws[draw], ref[w][draw])
            for row in rows:
                k = (*w, int(row["index"]))
                assert row["method"] == "S"
                s = decode(row, draws[draw], r.finish-gains[k][draw])
                data[k].append(describe(r, s, n, labels[k], draw))
        print("checked shard", part, flush=True)
    assert data.keys() == labels.keys()
    for k, rows in data.items():
        rows.sort(key=lambda x: x["draw"])
        step = 1 if labels[k]["category"] == "benefit" else 16
        assert [r["draw"] for r in rows] == list(range(0, 128, step))
    write(OUT/"decomposition.csv", [r for k in sorted(data) for r in data[k]])
    write(OUT/"sites.csv", [event_summary(data[k]) for k in sorted(data)])


if __name__ == "__main__":
    run()
