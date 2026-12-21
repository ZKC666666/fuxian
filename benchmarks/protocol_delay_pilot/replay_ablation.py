"""复核独立回放，找出两种策略首次动作分歧及超时前可观察到的位置周期。"""
import csv
from collections import Counter, defaultdict
from itertools import groupby

from check_dependencies import parse, blockers
from evaluate_priority import key, read, save


def repeated_tail(steps):
    # Only observed coordinates and goals, not internal Router state.
    end = max(steps)
    states = {t:{i:(d.pos,d.end,d.goal) for i,d in f.items()} for t,f in steps.items()}
    for period in range(1,33):
        start = end
        while start-period in states and states[start]==states[start-period]:
            start -= 1
        if end-start>=2*period:
            return start+1-period,period
    return 0,0


def point(p):
    return f"{p[0]}/{p[1]}"


def first_change(first,second):
    for t in sorted(first.keys() & second.keys()):
        a,b = first[t],second[t]
        assert a.keys()==b.keys()
        for i in sorted(a):
            assert a[i].pos==b[i].pos and a[i].goal==b[i].goal
            if a[i].end!=b[i].end:
                return dict(step=t,id=i,start=point(a[i].pos),before=point(a[i].end),after=point(b[i].end))
    return dict(step=0,id=0,start="",before="",after="")


def check_replay(folder, histories, serial, prior, results, counts):
    manifest = list(read(folder/"replay.csv"))
    searches = list(read(folder/"searches.csv"))
    totals = Counter(int(r["run"]) for r in searches)
    early = Counter(int(r["run"]) for r in searches if int(r["early"]))
    seen = set()
    summary = []
    for row in manifest:
        n,c,m = int(row["run"]),key(row),row["method"]
        assert n not in seen and int(row["special"])==0
        seen.add(n)
        assert c[0] in ("new12_9","new25_15") and c[1] in ("draw0","draw1")
        assert int(row["searches"])==totals[n]
        if m=="inherit":
            assert int(row["finish"])==int(prior[c][m])==-1 and totals[n]==0
        else:
            assert results[c][m]==int(row["finish"])
            stats = counts[c,m]
            assert stats["searches"]==totals[n] and stats["immediate"]==early[n]
            assert stats["edges"]==int(row["edges"])
        steps = serial[n]
        assert m not in histories[c]
        histories[c][m] = steps
        begin,period = 0,0
        if row["finish"]=="-1":
            assert max(steps)==500
            begin,period = repeated_tail(steps)
        last = max(steps)
        targets = [str(i) for i,d in steps[last].items() if d.goal!=(-1,-1)]
        summary.append(dict(**row,tail_start=begin,period=period,last_route_step=last,
                            last_active=" ".join(targets)))
    assert len(seen)==len(serial)==20 and len(histories)==4
    for row in searches:
        d = serial[int(row["run"])][int(row["step"])][int(row["id"])]
        assert d.goal!=(-1,-1) and int(row["length"])>=0
    save(folder/"tails.csv",summary)


def case_timeline(folder,histories):
    """提取最后两段运输及关键阻塞。按首次和末次收到运输命令计时。"""
    spans,waits = [],[]
    for (layout,variant),runs in histories.items():
        for method in ("coordinated","hybrid"):
            frames = runs[method]
            for i in ((53,54) if layout=="new12_9" else (7,33,79,92)):
                ts = [t for t,f in frames.items() if i in f and f[i].goal!=(-1,-1)]
                last = frames[ts[-1]][i]
                assert last.end==last.goal
                spans.append(dict(layout=layout,variant=variant,method=method,id=i,
                                  first=ts[0],last=ts[-1],goal=point(last.goal)))
    case = histories["new25_15","draw1"]
    for method in ("coordinated","hybrid"):
        crossing = 28 if method=="coordinated" else 38
        for t in range(28,crossing+1):
            frame = case[method][t]
            a,b = frame[7],frame[33]
            blocked = [7 in blockers((18,54),frame,33,f) for f in (0,1,2)]
            if method=="hybrid" and t<38:
                assert b.pos==b.end==(17,54) and any(blocked)
            if t==crossing:
                assert b.end==(18,54) and not any(blocked)
            waits.append(dict(method=method,step=t,drop7=point(a.pos),drop33=point(b.pos),
                              next33=point(b.end),current=int(blocked[0]),previous=int(blocked[1]),
                              planned=int(blocked[2])))
    save(folder/"routes.csv",spans)
    save(folder/"delay_33.csv",waits)


def verify_replays(folder,prior,results,counts):
    serial = defaultdict(dict)
    with (folder/"frames.csv").open(newline="") as stream:
        rows = csv.reader(stream)
        next(rows)
        for (n,t),group in groupby(rows,lambda r:(int(r[0]),int(r[1]))):
            assert t not in serial[n]
            frame = parse(group)
            for i,d in frame.items():
                assert sum(abs(x-y) for x,y in zip(d.pos,d.end))<=1
                if d.pos!=d.end:
                    assert all(not blockers(d.end,frame,i,f) for f in (0,1,2))
            serial[n][t] = frame
    histories = defaultdict(dict)
    check_replay(folder,histories,serial,prior,results,counts)
    case_timeline(folder,histories)
    changes = []
    for c,h in histories.items():
        for m,k in (("solo","early"),("solo","coordinated"),("early","hybrid"),
                    ("coordinated","hybrid"),("inherit","coordinated")):
            changes.append(dict(layout=c[0],variant=c[1],reference=m,method=k,
                                **first_change(h[m],h[k])))
    save(folder/"changes.csv",changes)
