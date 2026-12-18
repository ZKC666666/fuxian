"""从导出网格独立计算单滴可达性，核对现场、对照回放和上版输入。"""
from collections import deque
from itertools import product
from pathlib import Path
import sys

from evaluate_priority import read, save, key

DRAWS = ("draw0","draw1")
IDS = ("22","27")


def point(s):
    return tuple(map(int,s.split("/")))


def distance(p,q):
    return max(abs(p[0]-q[0]),abs(p[1]-q[1]))


def shortest(start,goal,blocked):
    # 与 C++ Router 分离，使用导出的不可用格，冻结该时点的其他液滴及障碍。
    if goal in blocked:
        return []
    parent = {start:None}
    queue = deque([start])
    while queue:
        x,y = queue.popleft()
        if (x,y)==goal:
            path = []
            p = goal
            while p is not None:
                path.append(p)
                p = parent[p]
            return path[::-1]
        for q in ((x,y+1),(x-1,y),(x+1,y),(x,y-1)):
            if min(q)<0 or max(q)>=60 or q in parent or q in blocked:
                continue
            parent[q] = (x,y)
            queue.append(q)
    return []


def indexed(path):
    rows = list(read(path))
    result = {(r["variant"],r["arm"],int(r["step"]),r["id"]):r for r in rows}
    assert len(rows)==len(result)
    return result


def verify_routes(root):
    runs = {(r["variant"],r["arm"]):r for r in read(root/"runs.csv")}
    assert len(runs)==10
    moves = indexed(root/"moves.csv")
    state = indexed(root/"state.csv")
    for r in read(Path("conflict_results/prefix_moves.csv")):
        arm = "two" if r["limit"]=="2" else "third"
        if r["drop"] in IDS:
            m = moves[r["variant"],arm,int(r["step"]),r["drop"]]
            assert (m["from"],m["to"])==(r["from"],r["to"])
    for v,end in zip(DRAWS,(128,131)):
        for arm in ("third","two","free","higher","independent"):
            expected = -1 if arm in ("third","free") else end
            assert int(runs[v,arm]["finish"])==expected
        for step in range(12,501):
            for d in IDS:
                m = moves[v,"third",step,d]
                assert m["from"]==m["to"]==("53/1" if d=="22" else "54/3")
                r = state[v,"third",step,d]
                assert (r["leader"],r["waiter"],r["pibt"])==("22","27","1")
                if d=="22":
                    assert "27" in r["goal_now"].split()
            if step>=13:
                assert state[v,"free",step,"22"]["waiter"]=="27"
        for arm in ("higher","independent"):
            for step in range(12,39):
                r = state[v,arm,step,"27"]
                assert r["leader"]==("27" if arm=="higher" else "0")
                m = moves[v,arm,step,"27"]
                if step<25:
                    assert m["from"]==m["to"]
                if step==25:
                    assert m["to"]=="54/4"
            assert runs[v,arm]["arrive27"]=="38"
        assert runs[v,"higher"]["arrive22"]=="41"
        assert runs[v,"independent"]["arrive22"]=="29"
        for step in range(11,30):
            for d,other in (("22","27"),("27","22")):
                dest = point(moves[v,"independent",step,d]["to"])
                for t in (step,step-1,step-2):
                    assert distance(dest,point(moves[v,"independent",t,other]["to"]))>=2
    return state


def check_maps(root,state):
    maps = {}
    for r in read(root/"maps.csv"):
        if r["arm"]=="third":
            k = r["variant"],int(r["step"]),r["id"]
            maps.setdefault(k,{})[point(r["cell"])] = r
    results = []
    for v,step,d in product(DRAWS,(12,25,200),IDS):
        cells = maps[v,step,d]
        snapshot = state[v,"third",step,d]
        start,goal = point(snapshot["pos"]),point(snapshot["goal"])
        for rule in ("frozen","no_history","omit_partner"):
            partner = {"27" if d=="22" else "22"} if rule=="omit_partner" else set()
            blocked = {q for q,r in cells.items() if int(r["region"]) or
                       set(r["now"].split())-partner or
                       (rule!="no_history" and set(r["old"].split())-partner)}
            route = shortest(start,goal,blocked)
            if d=="22" and rule!="omit_partner":
                assert not route and distance(goal,(54,3))==1
            if d=="22" and rule=="omit_partner":
                assert len(route)-1==3
            if d=="27" and rule=="frozen":
                assert len(route)-1==(18 if step==12 else 14)
            results.append(dict(variant=v,step=step,id=d,rule=rule,length=len(route)-1,
                                route=" ".join(f"{x}/{y}" for x,y in route)))
    save(root/"paths.csv",results)


def check_screen(root):
    original = {key(r):r for r in read(Path("conflict_results/outcomes.csv"))}
    rows = list(read(root/"screen.csv"))
    assert len(rows)==128
    assert {(key(r),r["method"]) for r in rows}==set(product(original,("original","D")))
    for r in rows:
        assert original[key(r)][r["method"]]==r["finish"]
    for name in ("original","D"):
        timeout = [r for r in rows if r["method"]==name and r["finish"]=="-1"]
        hit = [r for r in timeout if r["last_decision"]=="500" and int(r["blocked_steps"])>0]
        assert len(hit)==len(timeout) and min(int(r["blocked_steps"]) for r in hit)>=478
        print(name, "target covered at timeout",len(hit),"/",len(timeout),
              "layouts",len({r["layout"] for r in hit}))


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("必须启用核验断言")
    folder = Path(sys.argv[1])
    check_maps(folder,verify_routes(folder))
    check_screen(folder)
    print("Verified pair replay and frozen-grid paths.")
