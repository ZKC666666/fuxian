"""复核每次完整协议的分母，生成频率、配对耗时和恢复结果。"""
import csv
from collections import defaultdict
from pathlib import Path
from statistics import mean
import sys


def read(path):
    with path.open(encoding="utf-8", newline="") as f:
        return list(csv.DictReader(f))


def write(path, rows):
    with path.open("w", encoding="utf-8", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=list(rows[0]), lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)


def key(row):
    return int(row["case_id"]), int(row["trial"])


def average(values):
    return round(mean(values), 4) if values else ""


def load(folder):
    inputs = read(folder / "inputs.csv")
    cases = {int(c["case_id"]): c for c in inputs}
    assert len(cases) == len(inputs) == len({(c["ports"], c["branches"]) for c in inputs})
    raw = read(folder / "runs.csv")
    runs = {key(r): r for r in raw}
    assert len(runs) == len(raw)
    expected = set()
    for i, c in cases.items():
        assert c["layout"] == folder.name
        n, side = int(c["groups"]), int(c["side"])
        ports = [tuple(map(int, p.split("/"))) for p in c["ports"].split()]
        assert len(c["branches"]) == n and set(c["branches"]) <= set("OW")
        assert len(set(ports)) == len(ports) == 2*n
        for j, (x, y) in enumerate(ports):
            assert 0 <= x < side and 0 <= y < side and {0, side-1}.intersection((x, y))
            assert all(max(abs(x-u), abs(y-v)) >= 2 for u, v in ports[:j])
        count = int(c["selected"])
        assert count == (0 if runs[i, 0]["finish"] == "-1" else
                         int(c["commands"]) if folder.name == "exhaustive" else 16)
        expected.update((i, j) for j in range(count+1))
        sites = [(int(runs[i, j]["fault_step"]), int(runs[i, j]["drop"])) for j in range(1, count+1)]
        assert sites == sorted(set(sites))
    assert expected == runs.keys()
    events = defaultdict(list)
    for e in read(folder / "events.csv"):
        k, t = key(e), int(e["threshold"])
        assert k in runs and t in (0, 4, 8, 16)
        assert 0 < int(e["step"]) <= 500
        if t == 0:
            assert int(e["step"]) == 500
        if e["type"] == "mutual":
            members = set(e["cycle"].split())
            assert len(members) >= 2 and e["id"] in members and members.intersection(e["blockers"].split())
        if e["type"] == "solo":
            assert int(e["frozen_distance"]) > 0 and e["blockers"]
        events[k, t].append(e)
    for (i, j), r in runs.items():
        finish = int(r["finish"])
        assert finish == -1 or (1 <= finish <= 500 and r["pending"] == "0")
        if j:
            assert 0 < int(r["fault_step"]) <= int(runs[i, 0]["finish"])
            assert sum(abs(int(r["from_"+a])-int(r["to_"+a])) for a in "xy") == 1
        first = min((int(e["step"]) for e in events[(i, j), 4]
                     if e["type"] in ("solo", "mutual")), default=0)
        assert int(r["first"]) == first
        assert bool(r["switch_after"]) == (0 < first < 500 and first >= int(r["fault_step"]))
        assert bool(r["stable_from_200"]) == (finish < 0 and int(r["fault_step"]) <= 200)
        for field in ("solo_finish", "cross_finish", "late_solo", "late_cross"):
            start = 200 if field.startswith("late") else first
            gate = "stable_from_200" if field.startswith("late") else "switch_after"
            assert bool(r[field]) == bool(r[gate])
            if r[field]:
                assert int(r[field]) == -1 or start < int(r[field]) <= 500
    return cases, runs, events


def profile(events):
    types = {e["type"] for e in events}
    return "+".join(t for t in ("solo", "mutual") if t in types) or "neither"


def impact(rows, a, b):
    pairs = [(int(r[a]), int(r[b])) for r in rows]
    changes = [y-x for x, y in pairs if x > 0 and y > 0]
    return dict(n=len(rows), both_done=len(changes), mean_delta=average(changes),
                faster=sum(d < 0 for d in changes), equal=changes.count(0),
                slower=sum(d > 0 for d in changes), total_delta=sum(changes),
                rescued=sum(x < 0 < y for x, y in pairs), lost=sum(y < 0 < x for x, y in pairs),
                both_timeout=sum(x < 0 and y < 0 for x, y in pairs),
                mean_rescued_finish=average([y for x, y in pairs if x < 0 < y]))


def symmetric_pair(members):
    # 事后观察的几何形态，只用于描述已有数据，不作在线判据。
    if len(members) != 2:
        return False
    a, b = members
    x, y, gx, gy = (int(a[k]) for k in ("x", "y", "gx", "gy"))
    i, j, gi, gj = (int(b[k]) for k in ("x", "y", "gx", "gy"))
    return (sorted((abs(i-x), abs(j-y))) == [0, 2] and
            (gx, gy, gi, gj) == (2*i-x, 2*j-y, 2*x-i, 2*y-j))


def aggregate(root):
    frequency, effects, recovery, matched, evidence = [], [], [], [], []
    standard = {}
    for layout in ("default", "compact", "swap", "shuffle", "exhaustive"):
        cases, runs, events = load(root / layout)
        for fault in (False, True):
            subset = {k: r for k, r in runs.items() if bool(k[1]) == fault}
            if not subset:
                continue
            group = dict(layout=layout, fault=int(fault))
            matched_steps = []
            for (i, j), r in subset.items():
                r["clean"] = runs[i, 0]["finish"]
                branch = cases[i]["branches"]
                if not fault and layout == "default":
                    standard[branch] = r["finish"]
                if not fault and layout in ("swap", "shuffle", "compact"):
                    matched_steps.append(dict(standard=standard[branch], changed=r["finish"]))
            if matched_steps:
                matched.append(dict(layout=layout, **impact(matched_steps, "standard", "changed")))
            for t in (4, 8, 16, 0):
                keys = [k for k, r in subset.items() if t or r["finish"] == "-1"]
                if not keys:
                    continue
                tags = [profile(events[k, t]) for k in keys]
                frequency.append(dict(**group, threshold=t, n=len(keys),
                    solo_only=tags.count("solo"), mutual_only=tags.count("mutual"),
                    both=tags.count("solo+mutual"), neither=tags.count("neither"),
                    mutual_with_unreachable=sum(any(e["type"] == "mutual" and e["frozen_distance"] == "-1"
                                                    for e in events[k, t]) for k in keys),
                    done=sum(subset[k]["finish"] != "-1" for k in keys),
                    mean_finish=average([int(subset[k]["finish"]) for k in keys if subset[k]["finish"] != "-1"])))
            if fault:
                effects.append(dict(**group, comparison="fault-clean", **impact(subset.values(), "clean", "finish")))
                for tag in ("solo", "mutual", "solo+mutual", "neither"):
                    rows = [r for k, r in subset.items() if profile(events[k, 4]) == tag]
                    if rows:
                        effects.append(dict(**group, comparison="fault-clean_"+tag, **impact(rows, "clean", "finish")))
                new_solo = [r for (i, j), r in subset.items() if profile(events[(i, j), 4]) == "solo"
                            and profile(events[(i, 0), 4]) == "neither"]
                if new_solo:
                    effects.append(dict(**group, comparison="fault-clean_new_solo", **impact(new_solo, "clean", "finish")))
            early = [r for r in subset.values() if r["switch_after"]]
            timed_out = [r for r in early if r["finish"] == "-1"]
            if timed_out:
                effects.append(dict(**group, comparison="early_cross-solo_on_timeouts",
                                    **impact(timed_out, "solo_finish", "cross_finish")))
            for field in ("solo_finish", "cross_finish"):
                effects.append(dict(**group, comparison=field+"-basic", **impact(early, "finish", field)))
            late = {k: r for k, r in subset.items() if r["stable_from_200"] == "1"}
            for k, r in late.items():
                cycles = defaultdict(list)
                for e in events[k, 0]:
                    if e["type"] == "mutual":
                        cycles[e["cycle"]].append(e)
                for ids, members in cycles.items():
                    assert set(ids.split()) == {e["id"] for e in members}
                evidence.append(dict(**group, case_id=k[0], trial=k[1], profile=profile(events[k, 0]),
                    cycle_count=len(cycles), max_cycle=max(map(len, cycles.values()), default=0),
                    symmetric_pairs=sum(map(symmetric_pair, cycles.values())),
                    all_members_blocked=sum(all(e["frozen_distance"] == "-1" for e in cycle)
                                            for cycle in cycles.values()),
                    early_solo=r["solo_finish"], early_cross=r["cross_finish"],
                    late_solo=r["late_solo"], late_cross=r["late_cross"]))
            for tag in ("all", "solo", "mutual", "solo+mutual", "neither"):
                rows = [r for k, r in late.items() if tag == "all" or tag == profile(events[k, 0])]
                if rows:
                    recovery.append(dict(**group, profile=tag, **impact(rows, "late_solo", "late_cross")))
    write(root / "frequency.csv", frequency)
    write(root / "effects.csv", effects)
    write(root / "late_recovery.csv", recovery)
    write(root / "matched_layout.csv", matched)
    write(root / "stable_cases.csv", evidence)


def compare_repeats(root, repeats):
    """仅比较无故障输入。跨步搜索有时间上限，重复运行可能有差异。"""
    table = []
    for layout in ("swap", "shuffle"):
        reference = {}
        for rep, path in enumerate([root, *repeats], 1):
            inputs = {c["case_id"]: (c["branches"], c["ports"]) for c in read(path/layout/"inputs.csv")}
            rows = {r["case_id"]: r for r in read(path/layout/"runs.csv") if r["trial"] == "0"}
            assert rows.keys() == inputs.keys()
            if rep == 1:
                reference = inputs
                baseline = rows
            assert inputs == reference
            for i, r in rows.items():
                assert all(r[k] == baseline[i][k] for k in ("finish", "first", "trigger", "solo_finish", "late_solo"))
                fields = ("case_id", "finish", "switch_after", "solo_finish", "cross_finish", "late_solo", "late_cross")
                table.append(dict(layout=layout, repeat=rep, **{k: r[k] for k in fields}))
    write(root / "repeats.csv", table)


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("请勿关闭复核断言")
    aggregate(Path(sys.argv[1]))
    if len(sys.argv) > 2:
        compare_repeats(Path(sys.argv[1]), list(map(Path, sys.argv[2:])))
    print("Verified all five strata.")
