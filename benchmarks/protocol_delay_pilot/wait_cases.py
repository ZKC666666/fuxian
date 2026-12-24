"""以第一次不同的控制指令为起点，对齐 R 和 K 的后续任务时序。"""
from collections import Counter
from check_impact import read, write
from check_site_replay import key, ROOT
from trace_effects import Run, check_searches, differences, events, near


def indexed(path):
    rows = {}
    for r in read(path):
        k = key(r), r["method"]
        assert k not in rows
        rows[k] = r
    return rows


def decode(row, history, recovery, detail, sample):
    assert row["modules"] == history["modules"]
    run = Run(history, dict(finish=row["finish"], outcomes=sample["outcomes"],
                            **archive_columns(history, sample["n"])))
    check_searches(run, recovery)
    run.saved = events(detail, "saved")
    run.opened = events(detail, "released")
    run.checks = {(t,d):(w,cycle,early,ok) for t,d,w,cycle,early,ok in events(detail,"checks")}
    run.search = {(t,d):(size,x,y) for t,d,size,x,y in events(recovery,"bfs")}
    assert len(run.saved) == row["saves"]
    assert len(run.search) == row["bfs_count"]
    assert set(run.search) == {k for k,v in run.checks.items() if v[-1]}
    return run


def archive_columns(row, n):
    # 与旧版 Run 复用路线格式。本轮没有另存终点时序，按动作串独立推算到达步。
    cols = dict(arrival=[], issued=[], idle=[], detect=[])
    for raw in row["routes"].split()[3*n:]:
        issued, *_, path = raw.split("/")
        t = int(issued)
        cols["issued"].append(t)
        cols["arrival"].append(t+max(0, len(path)-1))
        cols["idle"].append(path.count("."))
        cols["detect"].append(t-1)
    return {k:" ".join(map(str,v)) for k,v in cols.items()}


def task(d, n):
    return (d-1)//2 if d<=2*n else (d-1)%n


def trigger(run, t, d):
    event = run.checks.get((t,d))
    if not event:
        return "none"
    _,cycle,early,ok = event
    kind = "immediate" if early else "cycle" if cycle else "wait"
    if not ok:
        return kind+"_closed"
    return kind if (t,d) in run.bfs else kind+"_failed"


def follows(run, t, d):
    return run.bfs.get((t,d)) == run.routes[d-1].point(t)


def first_action(a,b,change):
    t = min(change.values())
    ids = sorted(d for d,time in change.items() if time==t)
    for d in ids:
        x,y = a.routes[d-1],b.routes[d-1]
        assert x.issued==y.issued and x.start==y.start and x.target==y.target
        assert x.point(t-1)==y.point(t-1) and x.point(t)!=y.point(t)
    # 同拍多滴变化时优先记录采用独有 BFS 首步的滴，平局取最小编号，保留全体编号。
    actors = [d for d in ids if follows(a,t,d)!=follows(b,t,d)]
    d = (actors or ids)[0]
    x,y = a.routes[d-1],b.routes[d-1]
    p = x.point(t-1)
    n = a.n
    job = task(d,n)
    stage = "input" if d<=2*n else "terminal" if d>3*n else "detect"
    nearby = sum(r.issued<=t<=r.arrival and near(p,r.point(t-1))<=2
                 for i,r in enumerate(a.routes,1) if i!=d)
    saves = [(step,w) for step,i,w in b.saved if i==d and step<=t]
    reset, wait = max(saves, default=(0,0))
    opened = {(u,v) for step,u,v in b.opened if reset and reset<=step<=t}
    open_near = any(near(p,q)<=1 for q in opened)
    return dict(tick=t, drop=d, stage=stage, job=job, concurrent=" ".join(map(str,ids)),
                x=p[0], y=p[1], nearby=nearby, last_save=reset, count=wait,
                adjacent_release=int(open_near), into_release=int(y.point(t) in opened),
                trigger_R=trigger(a,t,d), trigger_K=trigger(b,t,d),
                bfs_R=int(follows(a,t,d)), bfs_K=int(follows(b,t,d)),
                move_R=x.path[t-x.issued], move_K=y.path[t-y.issued],
                arrive_R=x.arrival,arrive_K=y.arrival,arrival_gain=x.arrival-y.arrival,
                task_gain=a.end[job].arrival-b.end[job].arrival)


def decompose(a,b):
    # 选较慢一侧最后到达的任务，在两侧比较同一任务。正数表示 K 节省。
    slow,fast = (a,b) if a.finish>=b.finish else (b,a)
    j = slow.last[0]
    ready,op,move,idle = (x-y for x,y in zip(a.stage(j),b.stage(j)))
    slack = fast.finish-1-fast.end[j].arrival
    assert abs(a.finish-b.finish)==sum(x-y for x,y in zip(slow.stage(j),fast.stage(j)))-slack
    lead = max((2*j,2*j+1),key=lambda i:slow.routes[i].arrival)
    x,y = a.routes[lead],b.routes[lead]
    assert x.issued==y.issued
    # 同伴有可能在另一条轨迹上变成后到者，因此同时保留两滴及到齐时刻。
    peer = lead^1
    return dict(last=j,tie=int(len(slow.last)>1),input_gain=ready,op_gain=op,move_gain=move,
                wait_gain=idle,slack=slack,late_drop=lead+1,late_R=x.arrival,late_K=y.arrival,
                idle_R=x.path.count("."),idle_K=y.path.count("."),
                peer_R=a.routes[peer].arrival,peer_K=b.routes[peer].arrival,
                terminal_R=a.end[j].arrival,terminal_K=b.end[j].arrival)


def trace(folder, inputs):
    runs = indexed(folder/"runs.csv")
    assert set(runs)=={(k,m) for k in inputs for m in "RK"}
    if folder.name=="slack":
        old = indexed(ROOT/"slack_results/runs.csv")
        for k,r in runs.items():
            assert all(r[f]==old[k][f] for f in ("finish","modules","saves"))
    history = indexed(folder/"history.csv")
    recovery = indexed(folder/"recovery.csv")
    detail = indexed(folder/"events.csv")
    assert history.keys()==recovery.keys()==detail.keys()=={k for k,r in runs.items() if r["finish"]>0}
    actions, totals = [], []
    for k,sample in inputs.items():
        r,s = runs[k,"R"],runs[k,"K"]
        assert r["modules"]==s["modules"]
        item = dict(layout=k[0], variant=k[1], level=k[2], R=r["finish"], K=s["finish"],
                    searches_R=r["bfs_count"], searches_K=s["bfs_count"])
        totals.append(item)
        if min(item["R"],item["K"])<0:
            item.update(gain="",changed="")
            continue
        a,b = [decode(runs[q],history[q],recovery[q],detail[q],sample) for q in ((k,"R"),(k,"K"))]
        change = differences(a,b)
        item.update(gain=a.finish-b.finish, changed=len(change))
        if not change:
            assert a.finish==b.finish
            continue
        action = first_action(a,b,change)
        actions.append(dict(**item,**action,**decompose(a,b)))
    write(folder/"paired.csv",totals)
    write(folder/"first.csv",actions)
    selected = [r for r in actions if r["trigger_R"]=="immediate" and r["bfs_R"] and not r["bfs_K"]
                and r["move_K"]=="."]
    with (folder/"selected.txt").open("w", encoding="utf8", newline="\n") as out:
        for r in selected:
            print(*key(r),r["tick"],r["drop"],file=out)
    print(folder.name, "inputs", len(totals), "different commands", len(actions))
    print(Counter((r["trigger_R"],r["trigger_K"]) for r in actions))
    return actions


if __name__ == "__main__":
    from verify_wait import verify
    root = ROOT/"wait_results"
    for group, cases in zip(("slack","wait"),verify(root)):
        trace(root/group,cases)
