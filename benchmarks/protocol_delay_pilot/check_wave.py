"""独立复算新样本的首轮选址，核对计时与仿真结局。"""
from collections import defaultdict
from argparse import ArgumentParser
from math import ceil
from pathlib import Path
from statistics import mean, median

from audit_swap import check_geometry
from check_impact import read, write
from check_site_replay import ROOT, key
from check_swap import compare, online, LIMIT
from summarize_preview import mean_us, over
from verify_wave import validate

PARTS = ("placement", "dispatch", "obstacles", "crossing", "components", "plan",
         "candidates", "field", "wait", "assignment", "feedback", "other")


def read_trials(root):
    samples = validate(root)
    runs = defaultdict(dict)
    for r in read(root/"runs.csv"):
        k, m = key(r), r["method"]
        assert k in samples and m in ("A", "B") and m not in runs[k]
        n = r["n"]
        assert n == samples[k]["n"]
        assert r["finish"] == -1 or 3 <= r["finish"] <= LIMIT
        r["modules"] = tuple(map(int, r["modules"].split()))
        assert len(r["modules"]) == len(set(r["modules"])) == n
        assert all(1 <= v <= 16 for v in r["modules"])
        r["cycles"] = list(map(int, r["cycles_ns"].split()))
        assert len(r["cycles"]) == (LIMIT if r["finish"] < 0 else r["finish"])
        assert min(r["cycles"]) >= 0 and 0 <= r["choice_ns"] <= r["cycles"][2]
        assert m != "A" or r["choice_ns"] == 0
        r["eligible"] = r["i"] >= 0
        r["accept"] = m == "B" and r["eligible"]
        runs[k][m] = r
    assert runs.keys() == samples.keys()
    seen = {}
    for k, block in runs.items():
        assert set(block) == {"A", "B"}
        a, b = block["A"], block["B"]
        assert all(a[f] == b[f] for f in ("i","j","b_first"))
        pair = k[0], k[2]
        i, j = b["i"], b["j"]
        choice = i, j, a["modules"], b["modules"]
        if pair in seen:
            assert seen[pair] == choice
        else:
            seen[pair] = choice
            check_geometry(samples[k], "dense", dict(base=a["modules"], swap=b["modules"], i=i, j=j))
        expected = list(a["modules"])
        if i >= 0:
            assert 0 <= i < j < len(expected)
            expected[i], expected[j] = expected[j], expected[i]
        else:
            assert j == -1 and a["finish"] == b["finish"]
        assert tuple(expected) == b["modules"]
    assert sum(r["A"]["b_first"] for r in runs.values()) == len(runs)//2
    return samples, runs


def profile_summary(rows):
    total = sum(r["tick_ns"] for r in rows)
    control = [r["control_ns"] for r in rows]
    timed = [r["tick_ns"] for r in rows]
    def avg(name):
        return mean_us([r[name+"_ns"] for r in rows])
    return dict(cases=len(rows), control_us=mean_us(control), tick_us=mean_us(timed),
                control_over=over(control), tick_over=over(timed),
                paired_median_us=round(median((t-c)/1000 for t,c in zip(timed,control)),3),
                **{p+"_us": avg(p) for p in PARTS},
                **{p+"_pct":round(100*sum(r[p+"_ns"] for r in rows)/total,3) for p in PARTS},
                choice_us=avg("choice"))


def check_profile(root, runs):
    reference = {}
    for group in ("normal","stress","dense"):
        for r in read(ROOT/"swap_results"/group/"runs.csv"):
            if r["variant"] == "draw0" and r["method"] == "A":
                reference[group, key(r), "A"] = r["finish"]
    assert len(reference) == 224
    for k, block in runs.items():
        if k[1] == "draw0":
            for m, r in block.items():
                reference["replica", k, m] = r["finish"]
    detail = defaultdict(list)
    for r in read(root/"step3.csv"):
        group, m, n = r["group"], r["method"], r["n"]
        assert r["finish"] == reference.pop((group,key(r),m))
        assert sum(r[p+"_ns"] for p in PARTS) == r["tick_ns"]
        assert min(r[p+"_ns"] for p in PARTS) >= 0
        assert 0 <= r["choice_ns"] <= r["placement_ns"]
        assert r["dispatch_calls"] == r["plan_calls"] == r["feedback_calls"] == 1
        assert r["candidates_calls"] == r["assignment_calls"] == 1
        assert r["new_fields"] == r["field_calls"] == 2*n
        assert r["components_calls"] == n+1 and r["crossing_calls"] == 4
        assert r["obstacles_calls"] == 3 and r["wait_calls"] == 0
        label = "new" if group == "replica" else "archive"
        detail[label, m, r["side"], n].append(r)
        detail[label, m, 0, 0].append(r)
    assert not reference
    write(root/"profile_summary.csv", [
        dict(source=src, method=m, side=side, n=n, **profile_summary(rows))
        for (src,m,side,n),rows in sorted(detail.items())])


def timing(rows):
    cycles = sorted(t for r in rows for t in r["cycles"])
    third = [r["cycles"][2] for r in rows]
    choices = [r["choice_ns"] for r in rows]
    return dict(steps=len(cycles), total_ms=round(sum(cycles)/1e6,3), mean_us=mean_us(cycles),
                p99_us=cycles[ceil(0.99*len(cycles))-1]/1000, over=over(cycles),
                third_us=mean_us(third), third_over=over(third),
                choice_us=mean_us(choices), choice_over=over(choices))


def summarize(root, runs):
    groups = defaultdict(dict)
    for k,row in runs.items():
        for group in ("all", "n"+str(row["A"]["n"]), k[2],
                      "first4" if k[1] < "draw4" else "last4"):
            groups[group][k] = row
    reports, comparisons = [], []
    for name,data in groups.items():
        for m in "AB":
            rows = [b[m] for b in data.values()]
            reports.append(dict(group=name, method=m, **online(rows), **timing(rows)))
        pairs = [(k, b["A"]["finish"], b["B"]["finish"]) for k,b in data.items()]
        cap = sum((x if x>0 else LIMIT)-(y if y>0 else LIMIT) for _,x,y in pairs)
        comparisons.append(dict(group=name, capped_saved=cap, **compare(pairs,"replica")))
    write(root/"summary.csv",reports)
    write(root/"paired.csv",comparisons)


def repetition(root, repeat):
    def stable(path):
        for row in read(path):
            yield {k:v for k,v in row.items() if not k.endswith("_ns")}
    for filename in ("step3.csv", "runs.csv", "branches.csv", "example_paths.csv",
                     "example_routes.csv", "replica/inputs.csv"):
        assert list(stable(root/filename)) == list(stable(repeat/filename)), filename
    rows = []
    for directory in (root, repeat):
        for r in read(directory/"summary.csv"):
            if r["group"] == "all":
                rows.append(dict(run=len(rows)//2+1, **r))
    assert len(rows) == 4
    write(root/"repeat.csv",rows)
    print("Non-timing raw fields match for both runs.")


if __name__ == "__main__":
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("root",type=Path)
    parser.add_argument("--repeat",type=Path,help="与另一次完整复跑的原始记录比对")
    args = parser.parse_args()
    root = args.root
    samples, runs = read_trials(root)
    check_profile(root,runs)
    summarize(root,runs)
    if args.repeat:
        repetition(root,args.repeat)
    print("224 archived and 256 new paired timings verified, 1024 A/B pairs checked.")
