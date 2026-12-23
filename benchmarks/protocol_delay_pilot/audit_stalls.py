"""区分首次等待、最后一次接近目标和末段重复，不把位置重复当作完整状态证明。"""
from collections import defaultdict
from pathlib import Path
import sys

from check_impact import read, write
from check_site_replay import ROOT, key
from site_audit import distance
from site_audit import grid


def trace_key(row):
    return (*key(row), row["method"])


def points(field):
    return {i: tuple(p) for i, *p in (map(int,item.split("/")) for item in field.split())}


def suffix(values):
    """Find a repeating suffix covering at least three full periods."""
    for period in range(1,len(values)//3+1):
        i = len(values)-1
        while i >= period and values[i] == values[i-period]:
            i -= 1
        start = i+1-period
        if len(values)-start >= 3*period:
            return start+1, period
    return None, None


def separated(p,q):
    return max(abs(p[0]-q[0]),abs(p[1]-q[1]))>=2


def witness(folder, traces, routes):
    """仅检查三步局部替代动作，不把它当作跑完了整个流程。"""
    case=("new25_31","draw0",1,"B")
    positions=[points(p["positions"]) for p in traces[case]]
    goal=(27,40)
    assert (routes[case][3]["x"],routes[case][3]["y"])==goal
    assert all(p[3]==(28,40) and not separated(goal,p[4]) for p in positions[35:])
    past,now=positions[141],positions[142]
    assert now=={3:(28,40),4:(26,41),7:(28,43),8:(29,34)}
    modules={i:routes[case][i]["module"] for i in now}
    assert set(modules.values())=={50,59}
    rows=[]
    for tick,change in [(144,{4:(25,41)}),(145,{}),(146,{3:goal})]:
        after=now|change
        for i,p in after.items():
            assert distance(now[i],p)<=1 and all(0<=x<60 for x in p)
            for j in now:
                if i==j:
                    continue
                assert all(separated(p,s[j]) for s in (past,now,after))
                if modules[i]!=modules[j]:
                    assert separated(p,grid(60)[modules[j]])
        rows.append(dict(tick=tick,**{f"d{i}":f"{x}/{y}" for i,(x,y) in after.items()}))
        past,now=now,after
    assert now[3]==goal
    write(folder/"witness.csv",rows)


def diagnose(folder):
    old = {key(r):r for r in read(ROOT/"preview_results"/"by_input.csv") if -1 in r.values()}
    summary = {trace_key(r):r for r in read(folder/"replay.csv")}
    assert len(summary) == 48
    for k,r in summary.items():
        assert old[k[:3]][k[3]] == r["finish"]
    for r in read(ROOT/"preview_results"/"runs.csv"):
        k = trace_key(r)
        if k in summary:
            assert all(summary[k][f] == r[f] for f in ("commands","waits","finish"))
    routes, traces = defaultdict(dict), defaultdict(list)
    for r in read(folder/"targets.csv"):
        routes[trace_key(r)][r["id"]] = r
    for r in read(folder/"pulses.csv"):
        traces[trace_key(r)].append(r)
    assert len(traces) == 16
    witness(folder,traces,routes)
    rows, details = [], []
    for k, pulses in traces.items():
        assert [r["tick"] for r in pulses] == list(range(1,501))
        base = dict(zip(("layout","variant","level","method"),k))
        pos = [points(r["positions"]) for r in pulses]
        moves = [points(r["moves"]) for r in pulses]
        remaining = [t for t in routes[k].values() if not t["arrival"]]
        last_event = max(r["tick"] for r in pulses if r["starts"] or r["completions"])
        last_arrival = max(t["arrival"] for t in routes[k].values())
        start,period = suffix(pos)
        local_start,local_period = suffix([tuple(p.get(t["id"]) for t in remaining) for p in pos])
        rows.append(dict(**base,remaining=" ".join(str(t["id"]) for t in remaining),
                         last_arrival=last_arrival,last_event=last_event,
                         repeat_start=start,period=period,local_start=local_start,local_period=local_period))
        for t in remaining:
            i = t["id"]
            target = t["x"],t["y"]
            active = [(step,m[i]) for step,m in enumerate(moves,1) if i in m]
            waits = [step for step,cmd in active if cmd[:2]==cmd[2:]]
            assert len(waits)==t["idle"] and len(active)==t["moved"]+t["idle"]
            closest,first = min((distance(cmd[2:],target),step) for step,cmd in active)
            end = pos[-1][i]
            last_move = max((step for step,cmd in active if cmd[:2]!=cmd[2:]),default=0)
            details.append(dict(**base,id=i,module=t["module"],goal=f"{target[0]}/{target[1]}",
                                first_wait=min(waits,default=0),first_closest=first,closest=closest,
                                last_move=last_move,end=f"{end[0]}/{end[1]}",
                                tail_cells=len({p[i] for p in pos[-100:]})))
    write(folder/"stalls.csv",rows)
    write(folder/"unfinished.csv",details)


if __name__=="__main__":
    diagnose(Path(sys.argv[1]))
