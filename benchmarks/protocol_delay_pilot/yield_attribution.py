"""对每次追加让行做相邻回放对照。所有正差值均表示节省，阶段分解另按慢侧减快侧。"""
from collections import Counter, defaultdict
import re
from statistics import mean

from adaptive_stats import verified, key
from check_impact import read, write
from yield_manifest import DEST, select


def family(d, n):
    assert 1 <= d <= 4*n
    return (d+1)//2 if d <= 2*n else (d-1)%n+1


def arrival(tasks, d):
    n = len(tasks)
    stage = "arr1" if d % 2 else "arr2"
    if d > 2*n:
        stage = "darr" if d <= 3*n else "oarr"
    return tasks[family(d, n)][stage]


def close(tasks):
    return max(t["finish"] for t in tasks.values())


def last(tasks):
    end = close(tasks)
    return {i for i, t in tasks.items() if t["finish"] == end}


def joined(t):
    return max(t["arr1"], t["arr2"])


def split(left, right, members):
    """以慢侧的末项为锚。并列时选编号最小者分解时间，集合判断保留全部。"""
    slow, fast = sorted((left, right), key=close, reverse=True)
    tails = last(slow)
    j = min(tails)
    s, f = slow[j], fast[j]
    gap = close(slow)-close(fast)
    pair = joined(s)-joined(f)
    mix = s["mixfinish"]-f["mixfinish"]
    det = s["dfinish"]-f["dfinish"]
    raw = s["finish"]-f["finish"]
    slack = close(fast)-f["finish"]
    assert gap == raw-slack
    return dict(anchor=j, ties=len(tails), other=int(tails.isdisjoint(members)),
                switch=int(tails.isdisjoint(last(fast))), pair=pair, mix_extra=mix-pair,
                detect_extra=det-mix, terminal_extra=raw-det, slack=slack)


def audit_tasks(rows, run, n):
    assert set(rows) == set(range(1, n+1))
    if run["finish"]:
        assert close(rows) == run["finish"]
    else:
        assert not all(r["finish"] for r in rows.values())
    for r in rows.values():
        assert r["issued"] == 3 and r["mixmod"] > 0
        if r["finish"]:
            assert min(r["arr1"], r["arr2"]) >= 3
            assert joined(r) <= r["mixstart"] <= r["mixfinish"]-3
            assert r["mixfinish"] < r["dissued"] <= r["darr"] <= r["dstart"]
            assert r["dstart"]+2 <= r["dfinish"] < r["oissued"] <= r["oarr"] == r["finish"]-1


def spacing_paths(diffs, sources):
    """只沿新轨迹中当前或上一拍已占用的格子追踪，不把同时决策当先后关系。"""
    paths = {}
    ticks = {}
    for d in sorted(diffs, key=lambda row: row["tick"]):
        i = d["id"]
        assert i not in ticks
        ticks[i] = d["tick"]
        if i in sources:
            paths[i] = [i]
            continue
        links = re.findall(r"(\d+)([CPN]+)", d["against_new"])
        options = [paths[int(j)] for j, reason in links
                   if ("C" in reason or "P" in reason) and int(j) in paths and ticks[int(j)] < ticks[i]]
        if options:
            paths[i] = min(options,key=len) + [i]
    return paths


def effect(site, i, act, x, y, diffs):
    n = len(x)
    a, b = act["id"], act["peer"]
    assert act["method"] == "J" and a != b
    assert min(d["tick"] for d in diffs) == act["first"]
    assert {d["id"] for d in diffs if d["tick"] == act["first"]} <= {a, b}
    members = {family(d, n) for d in (a, b)}
    other = [d for d in diffs if family(d["id"], n) not in members]
    paths = spacing_paths(diffs, {a,b})
    targets = [p for j,p in paths.items() if family(j,n) not in members]
    longest = max(targets,key=len,default=[])
    slow = x if close(x) >= close(y) else y
    critical = [p for p in targets if p[-1] <= 2*n and family(p[-1],n) in last(slow)
                and arrival(slow,p[-1]) == joined(slow[family(p[-1],n)])]
    data = dict(site=site, index=i, base=diffs[0]["base"], arm=diffs[0]["arm"],
                hops=max(0,len(longest)-1), path=" ".join(map(str,longest)),
                linked_last=int(bool(critical)), last_path=" ".join(map(str,min(critical,key=len,default=[]))),
                tick=act["begin"], request=a, helper=b, resumed=act["resumed"],
                within=int(act["begin"] <= act["resumed"] <= act["end"]),
                first_other=min((d["tick"] for d in other), default=0),
                spacing=int(any(d["against_new"] or d["against_old"] for d in other)),
                active=int(any(1 in (d["old_in_new"], d["new_in_old"]) for d in other)),
                reserved=int(any(2 in (d["old_in_new"], d["new_in_old"]) for d in other)))
    for prefix, d in (("r", a), ("h", b)):
        k = family(d, n)
        partner = d+1 if d%2 else d-1
        data[prefix+"_ready"] = int(0 < arrival(x, partner) < act["begin"]) if d <= 2*n else -1
        data[prefix+"_last"] = int(arrival(x, d) == joined(x[k])) if d <= 2*n else -1
        data[prefix+"_arrival"] = arrival(x, d)-arrival(y, d)
        data[prefix+"_join"] = joined(x[k])-joined(y[k])
        data[prefix+"_finish"] = x[k]["finish"]-y[k]["finish"]
    return dict(**data, gain=close(x)-close(y), **split(x, y, members))


def timeout(site, tick, runs, actions, diffs):
    own = runs["CANCEL"]["occupied_by"]
    assert 0 < own < tick and runs["REOPEN"]["occupied_by"] == own
    old, = [a for a in actions["E"] if a["begin"] == own]
    start = [a for a in actions["REOPEN"] if a["begin"] == tick]
    assert not any(a["begin"] == tick for a in actions["CANCEL"])
    return dict(site=site, tick=tick, owner=old["id"], method=old["method"], began=own,
                last_applied=old["end"], new_request=start[0]["id"] if start else 0,
                peer=start[0]["peer"] if start else 0,
                cancel_diff=len(diffs["CANCEL"]), cancel=runs["CANCEL"]["finish"],
                reopen=runs["REOPEN"]["finish"], C=runs["C"]["finish"])


def summarize(pairs):
    result = []
    for cohort in ("fast", "slow"):
        group = [p for p in pairs if p["cohort"] == cohort]
        sign = 1 if cohort == "fast" else -1
        counts = Counter(p["layout"] for p in group)
        result.append(dict(cohort=cohort, count=len(group), layouts=len(counts),
                           **{k:round(mean(p[k] for p in group), 3)
                              for k in ("gain","initial","later","pair","mix_extra","detect_extra",
                                        "terminal_extra","slack","actions")},
                           same=sum(sign*p["initial"]>0 for p in group),
                           neutral=sum(not p["initial"] for p in group),
                           opposite=sum(sign*p["initial"]<0 for p in group),
                           **{k:sum(p[k] for p in group) for k in ("switch","other","active","reserved")}))
    return result


def patterns(events):
    for name, group in (("faster", [e for e in events if e["gain"] >= 10]),
                        ("slower", [e for e in events if e["gain"] <= -10]),
                        ("middle", [e for e in events if abs(e["gain"]) < 10])):
        yield dict(group=name, count=len(group), **{
            k:sum(r[k]>0 for r in group) for k in ("within","r_ready","r_last","r_arrival",
                "r_join","other","first_other","spacing","active","reserved","hops","linked_last")},
            multiple=sum(r["hops"]>=2 for r in group),
            helper_later=sum(r["h_join"]<0 for r in group),
            earlier_outside=sum(r["r_arrival"]>0 and r["other"] for r in group))


def readiness(events, sites):
    layouts = {s["site"]:s["layout"] for s in sites}
    for a,b in ((0,0),(0,1),(1,0),(1,1)):
        g = [e for e in events if e["r_ready"]==a and e["h_ready"]==b]
        yield dict(request_ready=a, helper_ready=b, count=len(g),
                   layouts=len({layouts[e["site"]] for e in g}),
                   faster=sum(e["gain"]>=10 for e in g), slower=sum(e["gain"]<=-10 for e in g))


def main():
    sites = list(read(DEST/"sites.csv"))
    assert sites == select()
    old = verified()
    runs, tasks = defaultdict(dict), defaultdict(lambda: defaultdict(dict))
    actions, diffs = defaultdict(lambda: defaultdict(list)), defaultdict(lambda: defaultdict(list))
    for r in read(DEST/"runs.csv"):
        assert r["arm"] not in runs[r["site"]]
        runs[r["site"]][r["arm"]] = r
    for t in read(DEST/"tasks.csv"):
        g = tasks[t["site"]][t["arm"]]
        assert t["task"] not in g
        g[t["task"]] = t
    for table, file in ((actions, "actions"), (diffs, "divergence")):
        for r in read(DEST/(file+".csv")):
            table[r["site"]][r["arm"]].append(r)
    assert set(runs) == set(tasks) == {s["site"] for s in sites}
    events, pairs, probes, incomplete = [], [], [], []
    for s in sites:
        site, n = s["site"], s["n"]
        trials, times = runs[site], tasks[site]
        group = old[key(s)]
        assert set(trials) == set(times)
        for tag, r in trials.items():
            if tag in ("A","C","E"):
                for k, v in r.items():
                    if k not in ("site", "occupied_by"):
                        assert group[tag][k] == v, (site, tag, k)
            audit_tasks(times[tag], r, n)
            assert all(t["mixmod"] == times["A"][j]["mixmod"] for j,t in times[tag].items())
            for method in "SJ":
                plans = [p for p in actions[site][tag] if p["method"] == method]
                assert len(plans) == r[method+"_started"]
                assert sum(p["changed"] for p in plans) == r[method+"_changed"]
        if s["missed"]:
            probes.append(timeout(site, s["missed"], trials, actions[site], diffs[site]))
        if s["cohort"] == "other":
            continue
        seq = [a for a in actions[site]["C"] if a["changed"]]
        tags = ["A"] + [f"P{i}" for i in range(1,len(seq))] + ["C"]
        if any(not trials[t]["finish"] for t in tags):
            incomplete.append(site)
            continue
        steps = []
        for i, a in enumerate(seq, 1):
            u,v = tags[i-1:i+1]
            ds = diffs[site][v]
            assert ds and all(d["base"] == u for d in ds)
            steps.append(effect(site, i, a, times[u], times[v], ds))
        gain = s["A"]-s["C"]
        assert sum(r["gain"] for r in steps) == gain
        members = {family(a[k], n) for a in seq for k in ("id","peer")}
        pairs.append(dict(site=site, layout=s["layout"], cohort=s["cohort"], actions=len(seq),
                          gain=gain, initial=steps[0]["gain"], later=gain-steps[0]["gain"],
                          active=max(p["active"] for p in steps), reserved=max(p["reserved"] for p in steps),
                          **split(times["A"], times["C"], members)))
        events.extend(steps)
    print("Intermediate timeouts", incomplete)
    print("Runs", sum(map(len, runs.values())), "actions", len(events), "timeouts probed", len(probes))
    for name, rows in (("events",events), ("pairs",pairs), ("timeouts",probes),
                       ("patterns",list(patterns(events))), ("readiness",list(readiness(events,sites))),
                       ("summary",summarize(pairs))):
        write(DEST/(name+".csv"), rows)


if __name__ == "__main__":
    main()
