"""将成对的命令差异与最后完工任务的各阶段耗时对齐。"""
from dataclasses import dataclass
from pathlib import Path
import sys

from check_impact import read, write
from check_site_replay import ROOT

DIR = {"R":(1,0), "L":(-1,0), "D":(0,1), "U":(0,-1), ".":(0,0)}


@dataclass
class Route:
    issued: int
    start: tuple
    arrival: int
    target: tuple
    path: str

    def point(self, tick):
        part = self.path[:max(0,tick-self.issued+1)]
        return (self.start[0]+part.count("R")-part.count("L"),
                self.start[1]+part.count("D")-part.count("U"))

    @classmethod
    def decode(cls, raw):
        t,x,y,a,u,v,path = raw.split("/")
        r = cls(int(t),(int(x),int(y)),int(a),(int(u),int(v)),path)
        assert r.issued+max(len(path)-1,0)==r.arrival and set(path)<=DIR.keys()
        assert r.point(r.arrival)==r.target
        return r


def near(p,q):
    return max(abs(p[0]-q[0]),abs(p[1]-q[1]))


class Run:
    def __init__(self,row,archive):
        self.n = n = len(row["outcomes"])
        self.finish = row["finish"]
        assert all(row[f]==archive[f] for f in ("outcomes","finish"))
        self.routes = [Route.decode(s) for s in row["routes"].split()]
        self.alerts = [tuple(map(int,s.split("/"))) for s in row["alerts"].split()]
        assert len(self.routes)==4*n and len(self.alerts)==n
        self.end = self.routes[3*n:]
        self.last = [i for i,r in enumerate(self.end) if r.arrival==self.finish-1]
        assert self.last and max(r.arrival for r in self.end)==self.finish-1
        for field,values in (("arrival",[r.arrival for r in self.end]),
                             ("issued",[r.issued for r in self.end]),
                             ("idle",[r.path.count(".") for r in self.end]),
                             ("detect",[r.issued-1 for r in self.end])):
            assert values == list(map(int,archive[field].split()))
        for k,(t,peer) in enumerate(self.alerts):
            r = self.end[k]
            assert t==r.issued
            assert r.target==((29,0) if row["outcomes"][k]=="O" else (0,29))
            active = [i+1 for i,x in enumerate(self.routes[:2*n]) if x.issued<=t<=x.arrival
                      and near(r.start,x.point(t-1))>2 and near(r.point(t),x.point(t-1))==2]
            assert (peer in active if peer else not active), (row["layout"],t,peer,active)

    def stage(self,k):
        l,r = self.routes[2*k:2*k+2]
        t = self.end[k]
        idle = t.path.count(".")
        ready = max(l.arrival,r.arrival)
        return ready,t.issued-1-ready,len(t.path)-idle,idle


def differences(first,second):
    # 记录每滴第一次命令或下发时刻变化，包含未移动和立即到达的任务。
    changes = {}
    for drop,(x,y) in enumerate(zip(first.routes,second.routes),1):
        if x.issued!=y.issued or x.start!=y.start:
            changes[drop] = min(x.issued,y.issued)
        elif x.path!=y.path:
            at = next((i for i,(a,b) in enumerate(zip(x.path,y.path)) if a!=b),
                      min(len(x.path),len(y.path)))
            changes[drop] = x.issued+at
    return changes


def witnesses(base,alternative,changes):
    # 同一滴、同一起点。在另一场景沿用原命令，是否会碰到已改变位置的其他滴？
    # 只在另一滴的路由活动期间检查，记录可证明的间距冲突，不假定其是唯一原因。
    for d,t in changes.items():
        x,y = base.routes[d-1],alternative.routes[d-1]
        if not (x.issued<=t<=x.arrival and y.issued<=t<=y.arrival and x.point(t-1)==y.point(t-1)):
            continue
        dest = x.point(t)
        for peer,prior in changes.items():
            if prior>t or peer==d:
                continue
            other = alternative.routes[peer-1]
            if not other.issued<=t<=other.arrival:
                continue
            old = base.routes[peer-1]
            for at in (t-1,t-2,t):
                if at<other.issued-1 or not old.issued-1<=at<=old.arrival:
                    continue
                if near(dest,other.point(at))<2 and near(dest,old.point(at))>=2:
                    yield f"{t}/{d}/{peer}/{at-t}"
                    break


def events(row,field):
    return [tuple(map(int,x.split("/"))) for x in row[field].split()]


def check_searches(run,log):
    run.resets = {(tick,d,w) for tick,d,w in events(log,"cleared")}
    run.bfs = {(tick,d):(u,v) for tick,d,length,u,v in events(log,"bfs") if length>0}
    run.overrides = {}
    for tick,d,x,y,u,v in events(log,"overrides"):
        assert run.routes[d-1].point(tick)==(u,v) and (x,y)!=(u,v)
        run.overrides[tick,d] = (u,v)


def recovery_evidence(slow,fast,change,n,final,reveal):
    # 探索性线索。快轨迹走了刚搜索出的首步，慢轨迹却原地等，且慢侧近四步内有额外清零。
    affected = []
    for d,t in change.items():
        if d>2*n or (t,d) not in fast.bfs:
            continue
        a,b = slow.routes[d-1],fast.routes[d-1]
        if not (a.issued<=t<=a.arrival and b.issued<=t<=b.arrival):
            continue
        if a.point(t-1)!=a.point(t) or b.point(t)!=fast.bfs[t,d] or (t,d) in slow.bfs:
            continue
        if any(drop==d and max(reveal,t-4)<=time<t
               for time,drop,_ in slow.resets-fast.resets):
            affected.append(d)
    late = [d for d in (2*final+1,2*final+2) if slow.routes[d-1].arrival==slow.stage(final)[0]]
    return dict(reset_inputs=" ".join(map(str,affected)),
                late_reset=int(any(d in affected for d in late)),
                recovery_diff=int(any((t,d) in slow.overrides or (t,d) in fast.overrides
                                      for d,t in change.items())))


def arm_details(k,m,base,flip):
    layout,level,j = k
    n = base.n
    source = 3*n+1+j
    change = differences(base,flip)
    reveal = base.end[j].issued-1
    assert reveal==flip.end[j].issued-1 and min(change.values())>reveal
    others = sorted((t,d) for d,t in change.items() if d!=source)
    t,d = others[0] if others else (0,0)
    slow,fast = (flip,base) if flip.finish>base.finish else (base,flip)
    final = slow.last[0]
    a,b = slow.stage(final),fast.stage(final)
    parts = [s-f for s,f in zip(a,b)]
    slack = fast.finish-1-fast.end[final].arrival
    gap = slow.finish-fast.finish
    assert sum(parts)-slack==gap
    inp,ops,moving,idle = parts
    return dict(layout=layout,level=level,flip=j,method=m,orig=base.finish,changed=flip.finish,
                reveal=reveal,source=source,source_diff=change.get(source,0),
                first_other=t,first_id=d,others=len(others),
                input_drops=sum(v<=2*n for _,v in others),
                final=final,final_tie=len(slow.last)>1,other_last=j not in slow.last,
                last_changed=base.last!=flip.last,gap=gap,input_delta=inp,ops_delta=ops,
                detect_delta=inp+ops,move_delta=moving,idle_delta=idle,slack=slack,
                first_changes=" ".join(f"{time}/{i}" for time,i in sorted((v,i) for i,v in change.items())),
                blocked_in_slow=" ".join(witnesses(fast,slow,change)),
                **recovery_evidence(slow,fast,change,n,final,reveal))

def terminal_only(a,b,j):
    # 事后记账。只把 j 的终点时刻替换为另一条轨迹的实测时刻。
    return max((b if i==j else a).end[i].arrival for i in range(a.n))+1


def load_history(root):
    def identity(r):
        return r["layout"],r["level"],r["flip"],r["method"]
    archived = {identity(r):r for r in read(ROOT/"wave_results"/"branches.csv")}
    diagnostics = {identity(r):r for r in read(root/"recovery.csv")}
    runs = {}
    modules = {}
    for r in read(root/"history.csv"):
        k = identity(r)
        a = archived.pop(k)
        assert r["variant"]==a["variant"]=="draw0"
        assert modules.setdefault((k[0],k[1],k[3]),r["modules"])==r["modules"]
        runs[k] = Run(r,a)
        check_searches(runs[k],diagnostics.pop(k))
    assert not archived and not diagnostics and len(runs)==2952
    return runs


def compare_cases(root,runs):
    arms,risks,cases = [],[],[]
    for orig in read(ROOT/"wave_results"/"effects.csv"):
        name,level,j = (orig[p] for p in ("layout","level","flip"))
        k = name,level,j
        a,b = [runs[name,level,-1,m] for m in "AB"]
        x,y = [runs[name,level,j,m] for m in "AB"]
        assert a.finish-b.finish==orig["before"] and x.finish-y.finish==orig["after"]
        assert (orig["before"]*orig["after"]<0)==bool(orig["reversal"])
        details = [arm_details(k,"A",a,x),arm_details(k,"B",b,y)]
        arms.extend(details)
        main = max(details,key=lambda r:r["gap"])
        same_sign = terminal_only(a,x,j)-terminal_only(b,y,j)
        cases.append(dict(**main,before=orig["before"],after=orig["after"],
                          reversal=orig["reversal"],ever_last=orig["ever_last"],
                          involved=orig["involved"],both_changed=int(all(r["gap"] for r in details)),
                          direct_only=int(same_sign*orig["before"]<0),
                          any_other=int(any(r["others"] for r in details)),
                          any_input=int(any(r["input_drops"] for r in details)),
                          any_block=int(any(r["blocked_in_slow"] for r in details if r["gap"]))))
        for current,other,loss in ((b,y,b.finish>a.finish),(y,b,y.finish>x.finish)):
            tick,peer = current.alerts[j]
            risks.append(dict(layout=name,level=level,flip=j,side="base" if current is b else "flip",
                              tick=tick,peer=peer,alarm=int(peer>0),
                              losing_swap=int(loss and orig["reversal"]),
                              late_other=int(current.finish>other.finish and j not in current.last)))
    assert len(cases)==1387 and sum(r["reversal"] for r in cases)==87
    write(root/"arms.csv",arms)
    write(root/"reversals.csv",[r for r in cases if r["reversal"]])
    write(root/"cases.csv",cases)
    write(root/"signals.csv",risks)
    return cases,risks


def summary(rows):
    return dict(cases=len(rows),other_commands=sum(r["any_other"] for r in rows),
                input_commands=sum(r["any_input"] for r in rows),
                witness=sum(r["any_block"] for r in rows),
                both_changed=sum(r["both_changed"] for r in rows),
                changed_finish=sum(r["gap"]>0 for r in rows),
                other_last=sum(r["other_last"] for r in rows if r["gap"]),
                last_changed=sum(r["last_changed"] for r in rows if r["gap"]),
                detect_later=sum(r["detect_delta"]>0 for r in rows if r["gap"]),
                ends_later=sum(r["move_delta"]+r["idle_delta"]>0 for r in rows if r["gap"]),
                recovery_diff=sum(r["recovery_diff"] for r in rows if r["gap"]),
                reset_cases=sum(bool(r["reset_inputs"]) for r in rows if r["gap"]),
                late_reset=sum(r["late_reset"] for r in rows if r["gap"]),
                direct_only=sum(r["direct_only"] for r in rows))


def analyse(root):
    cases,risks = compare_cases(root,load_history(root))
    write(root/"patterns.csv",[dict(reversal=x,**summary([r for r in cases if r["reversal"]==x]))
                                for x in (1,0)])
    scores = []
    for label in ("losing_swap","late_other"):
        hits,misses,false,quiet = (sum(r["alarm"]==a and r[label]==y for r in risks)
                                   for a,y in ((1,1),(0,1),(1,0),(0,0)))
        scores.append(dict(target=label,hits=hits,misses=misses,false_alarm=false,quiet=quiet,
                           precision=round(100*hits/(hits+false),3),
                           recall=round(100*hits/(hits+misses),3),
                           quiet_risk=round(100*misses/(misses+quiet),3)))
    write(root/"warnings.csv",scores)
    print("Verified 2952 histories and 1387 matched changes including 87 reversals.")


if __name__=="__main__":
    analyse(Path(sys.argv[1]))
