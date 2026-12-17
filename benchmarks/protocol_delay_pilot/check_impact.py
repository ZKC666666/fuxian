"""对照原始时间戳找最后到达的输入，并核对暂停后影响传到了哪一步。"""
from collections import defaultdict, Counter
from itertools import groupby
from pathlib import Path
from csv import DictReader, DictWriter
from statistics import mean
import sys


def read(path):
    with path.open(encoding="utf-8", newline="") as stream:
        for row in DictReader(stream):
            yield {k: int(v) if v.lstrip("-").isdigit() and k != "gates" else v for k, v in row.items()}


def groups(path, field):
    for i, items in groupby(read(path), key=lambda row: row["run"]):
        rows = list(items)
        index = {r[field]: r for r in rows}
        assert len(index) == len(rows)
        yield i, index


def write(path, rows):
    with path.open("w", encoding="utf-8", newline="") as stream:
        writer = DictWriter(stream, fieldnames=rows[0], lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)


def audit(run, ops, routes):
    assert run["op_count"] == len(ops) and run["route_count"] == len(routes)
    complete = run["finish"] > 0
    incoming = defaultdict(list)
    for d, t in routes.items():
        op = ops[t["op"]]
        assert t["issued"] == op["placed"] > ops[t["producer"]]["finish"] > 0
        assert 0 <= t["ordered_wait"] <= t["idle"]
        forced = run["withheld"] if d == run["drop"] else 0
        assert t["idle"] == forced + sum(t[s] for s in ("ordered_wait","queue","current","history","planned","other"))
        if t["arrived"]:
            assert t["issued"] <= t["arrived"] <= 500
            assert t["moved"] + t["idle"] in (0, t["arrived"] - t["issued"] + 1)
            if t["moved"] == 0:
                assert t["issued"] == t["arrived"] and not t["first_move"]
        else:
            assert not complete
        incoming[t["op"]].append(d)
    for i, o in ops.items():
        gates = [int(x) for x in o["gates"].split()]
        parents = [routes[d]["producer"] for d in incoming[i]] + gates
        if o["placed"]:
            assert o["ready"] == max((ops[p]["finish"] for p in parents), default=0)+1
            assert o["ready"] <= o["placed"]
        if not o["finish"]:
            assert not complete
            continue
        assert o["placed"] <= o["arrived"] <= o["start"]
        assert o["finish"] == o["start"] + o["duration"] + o["output_wait"]
        assert o["arrived"] == max((routes[d]["arrived"] for d in incoming[i]), default=o["placed"])
        assert o["held"] <= o["start"] - o["arrived"]
    if complete:
        assert max(o["finish"] for o in ops.values()) == run["finish"]
        if run["layout"] == "review12":
            assert len({o["start"] for o in ops.values() if o["type"] == "mix"}) == 1
    return incoming


def backtrace(run, ops, routes, incoming):
    # This is an observed precedence chain. Resource interference is measured separately.
    last = {i for i, o in ops.items() if o["finish"] == run["finish"]}
    stack, visited, edges = list(last), set(), set()
    while stack:
        i = stack.pop()
        if i in visited:
            continue
        visited.add(i)
        op = ops[i]
        gates = [int(g) for g in op["gates"].split()]
        if gates:
            stack.extend(g for g in gates if ops[g]["finish"] + 1 == op["ready"])
        for d in incoming[i]:
            t = routes[d]
            if t["arrived"] == op["arrived"] and (not gates or t["moved"]):
                stack.append(t["producer"])
                edges.add(d)
    return last, visited, edges


def family(r):
    if r["layout"] == "review12":
        return "review"
    if r["layout"].startswith("default"):
        return "default"
    return "swap" if r["variant"] == "original" else "flip"


def pause_effect(run, ops, routes, base):
    ref, before, old_routes, chain, visited = base
    d = run["drop"]
    t, old = routes[d], old_routes[d]
    i = t["op"]
    assert run["at"] == old["first_move"] == t["first_move"] and i == old["op"]
    assert (old["x"], old["y"]) == (t["x"], t["y"])
    assert 1 <= run["withheld"] <= run["pause"]
    delta = lambda a, b: a-b if a > 0 else ""
    return dict(run=run["run"], base=ref["run"], family=family(run), layout=run["layout"],
                variant=run["variant"], drop=d, target=ops[i]["name"], type=ops[i]["type"],
                on_chain=int(d in chain), feeds_chain=int(i in visited),
                at=run["at"], pause=run["pause"], withheld=run["withheld"],
                arrival_delta=delta(t["arrived"], old["arrived"]),
                start_delta=delta(ops[i]["start"], before[i]["start"]),
                protocol_delta=delta(run["finish"], ref["finish"]), finish=run["finish"])


def summary(rows):
    groups_by = defaultdict(list)
    for r in rows:
        for f in (r["family"], "all"):
            for chain in ("all", r["on_chain"]):
                for pause in (r["pause"], "all"):
                    groups_by[f, chain, pause].append(r)
    for (f, chain, pause), sample in groups_by.items():
        done = [r for r in sample if r["finish"] > 0]
        diffs = [r["protocol_delta"] for r in done]
        yield dict(family=f, on_chain=chain, pause=pause, n=len(sample), completed=len(done),
                   timeout=len(sample)-len(done), slower=sum(t>0 for t in diffs),
                   same=diffs.count(0), faster=sum(t<0 for t in diffs),
                   later_arrival=sum(r["arrival_delta"]>0 for r in done),
                   later_start=sum(r["start_delta"]>0 for r in done),
                   mean_delta=round(mean(diffs),4) if done else "")


def branch_pairs(baselines, effects):
    # Compare only decisions issued before the first different outcome is available.
    lookup = {(r["base"], r["drop"], r["pause"]): r for r in effects}
    for (layout, variant), (run, ops, routes, _, _) in baselines.items():
        if variant in ("original","pass"):
            continue
        original = "pass" if layout=="review12" else "original"
        base, initial, old, _, _ = baselines[layout,original]
        changes = [i for i,(x,y) in enumerate(zip(run["outcomes"],base["outcomes"])) if x!=y]
        assert len(changes)==1
        name = ("check_" if original=="pass" else "detect_")+str(changes[0])
        op, = [i for i,o in initial.items() if o["name"]==name and o["block"]=="start"]
        reveal = initial[op]["finish"]
        assert ops[op]["finish"] == reveal
        for d,t in old.items():
            if not 0 < t["first_move"] <= reveal:
                continue
            assert all(t[k] == routes[d][k] for k in ("op","first_move","x","y","producer"))
            for k in (1,5,10):
                a,b = (lookup[i,d,k] for i in (base["run"],run["run"]))
                def outcome(r):
                    x = r["protocol_delta"]
                    return "timeout" if x=="" else "slower" if x>0 else "faster" if x<0 else "same"
                yield dict(layout=layout,variant=variant,reveal=reveal,drop=d,at=t["first_move"],pause=k,
                           original_run=a["run"],changed_run=b["run"],original_delta=a["protocol_delta"],
                           changed_delta=b["protocol_delta"],original_status=outcome(a),changed_status=outcome(b))


def main(root):
    baselines, chains, effects, waits = {}, [], [], []
    run_rows = list(read(root/"runs.csv"))
    raw_ops = groups(root/"operations.csv","op")
    raw_routes = groups(root/"routes.csv","drop")
    for r in run_rows:
        i, ops = next(raw_ops)
        j, routes = next(raw_routes)
        assert i == j == r["run"]
        incoming = audit(r,ops,routes)
        key = r["layout"], r["variant"]
        if r["pause"]:
            effects.append(pause_effect(r,ops,routes,baselines[key]))
            continue
        assert r["finish"] > 0
        last, visited, edges = backtrace(r,ops,routes,incoming)
        if r["method"] == "ordered":
            assert key not in baselines
            baselines[key] = (r,ops,routes,edges,visited)
        for op in sorted(visited):
            o = ops[op]
            chains.append(dict(run=i,layout=r["layout"],variant=r["variant"],method=r["method"],
                               final=int(op in last), op=op, name=o["name"], type=o["type"],
                               ready=o["ready"], start=o["start"], finish=o["finish"],
                               last_inputs=" ".join(str(d) for d in incoming[op] if d in edges),
                               gates=o["gates"]))
        waits.append(dict(run=i,layout=r["layout"],variant=r["variant"],method=r["method"],
            finish=r["finish"], placement=sum(o["placed"]-o["ready"] for o in ops.values()),
            after_arrival=sum(o["start"]-o["arrived"] for o in ops.values()),
            output_space=sum(o["output_wait"] for o in ops.values()),
            idle=sum(t["idle"] for t in routes.values()),
            **{k:sum(t[k] for t in routes.values()) for k in ("ordered_wait","queue","current","history","planned","other")},
            partner_wait=sum(ops[t["op"]]["arrived"]-t["arrived"] for t in routes.values()),
            synchronized_wait=sum(o["ready"]-1-max(ops[routes[d]["producer"]]["finish"]
                                  for d in incoming[i]) for i,o in ops.items() if o["block"]=="merge")))
    assert next(raw_ops,None) is None and next(raw_routes,None) is None
    expected = Counter((r["run"],d,k) for r,_,routes,_,_ in baselines.values()
                       for d,t in routes.items() if t["first_move"] for k in (1,5,10))
    assert expected == Counter((r["base"],r["drop"],r["pause"]) for r in effects)
    write(root/"chains.csv",chains)
    write(root/"waits.csv",waits)
    write(root/"effects.csv",effects)
    write(root/"summary.csv",list(summary(effects)))
    write(root/"branch_pairs.csv",list(branch_pairs(baselines,effects)))
    print(len(run_rows),"runs,",len(baselines),"paired inputs,",len(effects),"interventions verified")


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("请勿禁用复核断言")
    main(Path(sys.argv[1]))
