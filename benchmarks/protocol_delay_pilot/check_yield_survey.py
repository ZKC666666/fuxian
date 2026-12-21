"""按调查预案核查实验输入、逐次让行、重复序列及每个完整仿真的结果。"""
from collections import Counter, defaultdict
from pathlib import Path
from statistics import mean
import sys

from check_impact import read as numeric
from evaluate_priority import read, save, key, group
from frozen_pair import point, apart, verify

METHODS = ("base", "distance", "stage", "fixed", "prior")
LEVELS = ("old", "0", "1", "2")


def identity(r):
    return r["level"], *key(r)


def ports(row):
    n = int(row["n"])
    mapping = {k: point(v) for k, v in (p.split("=") for p in row["ports"].split())}
    assert len(mapping) == len(set(mapping.values())) == 2*n
    return tuple(tuple(mapping[f"dispense_{c}_{i}" if n == 12 else f"source_{i}_{c}"]
                       for c in "ab") for i in range(n))


def check_inputs(folder, archive):
    items = list(read(folder/"inputs.csv"))
    assert len(items) == len(set(map(identity, items))) == 512
    old = [r for r in items if r["level"] == "old"]
    assert [{k: v for k, v in r.items() if k != "level"} for r in old] == list(read(archive/"inputs.csv"))
    fresh = [r for r in items if r["level"] != "old"]
    layouts = group(fresh, lambda r: r["layout"])
    assert Counter(rows[0]["n"] for rows in layouts.values()) == dict.fromkeys(("9","12","15","25"), 16)
    physical = lambda r: frozenset(p for pair in ports(r) for p in pair)
    prior = set(map(physical, old))
    current = set(map(physical, fresh))
    print("physical old/new/shared", len(prior), len(current), len(current & prior))
    assert len(prior) == len(current) == 64 and not prior & current
    assert not set(map(ports, old)) & set(map(ports, fresh))
    for rows in layouts.values():
        assert len(rows) == 6 and len(set(map(physical, rows))) == 1
        assert len({r["outcomes"] for r in rows}) == 2
        for sample in group(rows, key).values():
            assert len({r["outcomes"] for r in sample}) == 1
            assert [r["level"] for r in sample] == ["0","1","2"]
            original = ports(sample[0])
            n = len(original)
            for row, swaps in zip(sample, (0, n//4, n//2)):
                for i, (a, b) in enumerate(ports(row)):
                    assert a == original[i][0] and b == original[i ^ 1 if i < swaps*2 else i][1]
                    dist = max(abs(x-y) for x,y in zip(a,b))
                    assert dist == ((29 if n in (9,12) else 59) if i < swaps*2 else 2)
    return {identity(r): mean(abs(x-u)+abs(y-v) for (x,y),(u,v) in ports(r)) for r in items}


def classify(e, frames):
    """请求者一旦移动就结束观察。回原位与已让出间距分开处理。"""
    state = "censored"
    reversed_order = []
    end = e["step"]
    for f in frames:
        assert state == "censored" and f["step"] == end+1
        end += 1
        reversed_order.append(0 <= f["rank_b"] < f["rank_a"])
        if f["a"] != e["from_a"]:
            state = "moved"
            assert e["next_move_a"] == end
        elif apart(point(f["b"]), point(e["wanted"])):
            state = "cleared"
        elif f["b"] == e["from_b"]:
            state = "returned"
    return dict(e, end=end, state=state, flip_next=int(any(reversed_order[:1])),
                flip=int(any(reversed_order)), observed=len(frames))


def starts(folder, runs, archived):
    frames = group(numeric(folder/"follow.csv"), lambda r: r["event"])
    events = list(numeric(folder/"grants.csv"))
    levels = Counter((e["run"], e["depth"]) for e in events)
    for r in runs:
        i = r["run"]
        r["direct"], r["chain"] = levels[i,1], levels[i,2]
        assert r["direct"]+r["chain"] == r["edges"]
    assert len(events) == sum(r["edges"] for r in runs)
    shifts = Counter()
    attempts = []
    for serial, e in enumerate(events, 1):
        assert serial == e["event"]
        if (e["depth"] != 1 or e["from_a"] != e["to_a"] or e["to_b"] != e["suggested"]
                or e["from_b"] == e["to_b"]):
            continue
        shifts[e["run"]] += 1
        if not apart(point(e["wanted"]), point(e["to_b"])):
            assert 0 <= e["rank_a"] < e["rank_b"]
            attempts.append(classify(e, frames.pop(serial, [])))
    assert not frames
    for r in runs:
        r["shifts"] = shifts[r["run"]]
    save(folder/"attempts.csv", attempts)
    if archived is not None:
        verify(folder, next(e for e in attempts if e["run"] == archived and e["step"] == 495))
    return attempts


def streaks(attempts):
    def same(e):
        return tuple(e[k] for k in ("run","a","b","wanted","from_a","from_b"))

    for seq in group(attempts, same).values():
        chain = []
        for e in seq:
            if chain:
                p = chain[-1]
                if not (p["state"] == "returned" and p["end"] < e["step"] <= p["end"]+8
                        and (not p["next_move_a"] or p["next_move_a"] > e["step"])):
                    if len(chain) >= 3:
                        yield chain
                    chain = []
            chain.append(e)
        if len(chain) >= 3:
            yield chain


def diagnose(folder, runs, attempts):
    cycles = defaultdict(list)
    rows = []
    for seq in streaks(attempts):
        e = seq[0]
        cycles[e["run"]].append(seq)
        rows.append(dict(run=e["run"], a=e["a"], b=e["b"], wanted=e["wanted"],
                         start=e["step"], last=seq[-1]["step"], end=seq[-1]["end"], count=len(seq),
                         last_state=seq[-1]["state"], flipped=sum(x["flip"] for x in seq)))
    save(folder/"repeats.csv", rows)
    by_run = group(attempts, lambda e: e["run"])
    for r in runs:
        cases = by_run[r["run"]]
        seqs = cycles[r["run"]]
        states = Counter(e["state"] for e in cases)
        r.update(starts=len(cases), flips=sum(e["flip"] for e in cases),
                 next_flips=sum(e["flip_next"] for e in cases),
                 both=sum(e["flip"] for e in cases if e["state"]=="returned"),
                 repeats=len(seqs), longest=max(map(len, seqs), default=0),
                 last_repeat=max((s[-1]["end"] for s in seqs), default=0))
        for s in ("returned","cleared","moved","censored"):
            r[s] = states[s]
    save(folder/"diagnosis.csv", runs)
    save(folder/"timeouts.csv", [r for r in runs if r["finish"] < 0])

def summarize(folder, runs, distances):
    timings = defaultdict(dict)
    for r in runs:
        timings[identity(r)][r["method"]] = r["finish"]
    assert set(timings) == set(distances) and len(runs) == 2560
    assert all(set(d) == set(METHODS) and d["base"] > 0 for d in timings.values())
    summary, space = [], []
    for level in (*LEVELS, "new"):
        selected = [r for r in runs if (r["level"] != "old" if level=="new" else r["level"]==level)]
        for method in METHODS:
            rows = [r for r in selected if r["method"] == method]
            completed = [r for r in rows if r["finish"] > 0]
            delta = [timings[identity(r)]["base"] - r["finish"] for r in completed]
            total = lambda k: sum(r[k] for r in rows)
            count = lambda k: sum(r[k]>0 for r in rows)
            result = dict(level=level, method=method, samples=len(rows), done=len(completed),
                          interrupted=count("returned"), repeated=count("repeats"),
                          layouts=len({r["layout"] for r in rows if r["returned"]}),
                          late=sum(r["finish"]<0 and r["last_repeat"]>=492 for r in rows),
                          faster=sum(d>0 for d in delta), tied=delta.count(0), slower=sum(d<0 for d in delta),
                          paired_saved=sum(delta), paired_base=sum(timings[identity(r)]["base"] for r in completed),
                          early_wait_pct=round(100*total("early_wait")/total("early_commands"), 3))
            for k in ("direct","chain","shifts","starts","returned","cleared","moved","censored",
                      "flips","next_flips","both","repeats"):
                result[k] = total(k)
            summary.append(result)
            if method == "base":
                cases = [timings[identity(r)] for r in rows]
                best = [min(t for t in case.values() if t>0) for case in cases]
                ref = total("finish")
                space.append(dict(level=level, mean_input_distance=round(mean(distances[identity(r)] for r in rows), 3),
                                  base=ref, hindsight=sum(best), potential=ref-sum(best),
                                  percent=round(100*(ref-sum(best))/ref,3),
                                  improved=sum(c["base"]>b for c,b in zip(cases,best))))
    save(folder/"summary.csv", summary)
    save(folder/"space.csv", space)


def exploratory(folder, runs):
    """看完预定统计后补充的分组。用 base 统一分层，不按待评估方法的表现分组。"""
    fresh = [r for r in runs if r["level"] != "old"]
    cases = group(fresh, identity)
    base = [r for r in fresh if r["method"] == "base"]
    rate = lambda r: r["early_wait"]/r["early_commands"]
    strata = defaultdict(list)
    # 每个规模和配对档各有 16 个布局，按两份分支的平均等待率对半分。
    for rows in group(base, lambda r: (r["level"], r["layout"].split("_")[0])).values():
        layouts = group(rows, lambda r: r["layout"])
        ordered = sorted(layouts, key=lambda name: (mean(map(rate, layouts[name])), name))
        assert len(ordered) == 16
        for index,name in enumerate(ordered):
            strata["lower_wait" if index<8 else "higher_wait"].extend(layouts[name])
    for r in base:
        strata["base_return" if r["returned"] else "base_no_return"].append(r)
    results = []
    for name, reference in strata.items():
        samples = [cases[identity(r)] for r in reference]
        gap = sum(r["finish"]-min(x["finish"] for x in s if x["finish"]>0)
                  for r,s in zip(reference,samples))
        for method in METHODS:
            rows = [x for s in samples for x in s if x["method"]==method]
            results.append(dict(subset=name, method=method, n=len(rows),
                                base_wait_pct=round(100*mean(map(rate, reference)),3),
                                interrupted=sum(bool(r["returned"]) for r in rows),
                                repeated=sum(bool(r["repeats"]) for r in rows),
                                timeout=sum(r["finish"]<0 for r in rows), base_gap=gap))
    save(folder/"subsets.csv", results)


def main(folder):
    if not __debug__:
        raise RuntimeError("请开启 Python 断言")
    archive = Path(__file__).resolve().parents[2]/"task_results"
    distances = check_inputs(folder, archive)
    runs = list(read(folder/"runs.csv"))
    archived = {(*key(r), r["method"]): r for r in numeric(archive/"runs.csv") if r["round"]==1}
    for i,r in enumerate(runs, 1):
        for k in ("run","finish","early_commands","early_wait","commands","waits","edges"):
            r[k] = int(r[k])
        assert r["run"]==i and (r["finish"]==-1 or 0<r["finish"]<=500)
        if r["level"] == "old":
            old = archived[(*key(r), r["method"])]
            assert old["finish"] == r["finish"] and old["edges"] == r["edges"]
    target, = [r["run"] for r in runs if r["level"]=="old" and r["method"]=="prior"
               and key(r)==("new25_7","draw1")]
    attempts = starts(folder, runs, target)
    diagnose(folder, runs, attempts)
    summarize(folder, runs, distances)
    exploratory(folder, runs)


if __name__ == "__main__":
    main(Path(sys.argv[1]))
