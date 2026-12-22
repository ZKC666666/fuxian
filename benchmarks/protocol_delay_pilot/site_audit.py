"""按当时的输入位置和模块占用，离线检查局部选址机会。"""
from functools import lru_cache


def distance(p,q):
    return abs(p[0]-q[0])+abs(p[1]-q[1])


def parse_positions(row):
    pairs = (token.split("=") for token in row["positions"].split())
    return {int(k): tuple(map(int,p.split("/"))) for k,p in pairs}


@lru_cache(None)
def grid(side):
    axis=range(4,side-3,6)
    return dict(enumerate(((x,y) for y in axis for x in axis),1))


def cost(center, sources):
    x,y=center
    if len(sources)==1:
        return distance(center,sources[0])
    a,b=sources
    return max(distance(a,(x-1,y)),distance(b,(x+1,y)))


def flexible(side,sources,busy,others,initial):
    # 只查能严格改善当前最好值的整数中心。芯片外沿保留一格。
    best=initial
    shifts=(0,) if len(sources)==1 else (-1,1)
    left,top,right,bottom=2,2,side-3,side-3
    for (x,y),dx in zip(sources,shifts):
        left=max(left,x-dx-best+1)
        right=min(right,x-dx+best-1)
        top=max(top,y-best+1)
        bottom=min(bottom,y+best-1)
    if left>right or top>bottom:
        return best
    # 新区域与已预留的 3×3 模块间留一格，与其他液滴也留一格。
    for y in range(top,bottom+1):
        for x in range(left,right+1):
            score=cost((x,y),sources)
            if score>=best:
                continue
            if any(abs(u-x)<4 and abs(v-y)<4 for u,v in busy):
                continue
            if any(abs(u-x)<3 and abs(v-y)<3 for u,v in others):
                continue
            best=score
    return best


def audit_sites(run,ops,routes,incoming,frames):
    side=30 if run["n"]<=12 else 60
    modules=grid(side)
    assert len(modules)==(16 if side==30 else 81)
    for d,r in routes.items():
        p=frames[r["issued"]][d]
        r["direct"]=distance(p,(r["x"],r["y"]))
        r["extra"]=r["moved"]-r["direct"]
        assert r["extra"]>=0 and r["extra"]%2==0
    # 仅用于事后核算，不能把实际输出分支用于选择工位。
    outgoing={r["producer"]:r for r in routes.values()}
    for i,o in ops.items():
        if not o["module"]:
            continue
        t=o["placed"]
        reserved={u["module"] for j,u in ops.items() if u["module"] and
                  (u["placed"],j)<(t,i) and u["finish"]>=t}
        drops=sorted(incoming[i],key=lambda d:routes[d]["x"])
        assert len(drops) in (1,2)
        sources=[frames[t][d] for d in drops]
        others=[p for d,p in frames[t].items() if d not in drops]
        occupied=others if o["type"]=="detect" and len(drops)==2 else []
        free=[k for k,(x,y) in modules.items() if k not in reserved and
              not any(abs(x-u)<=1 and abs(y-v)<=1 for u,v in occupied)]
        sx,sy=map(sum,zip(*sources))
        n=len(sources)
        def score(k):
            x,y=modules[k]
            return (n*x-sx)**2+(n*y-sy)**2
        # 先重建实际选择，防止在错误的可用集合上比较。
        assert min(free,key=score)==o["module"], (run["run"],i,free,o)
        center=modules[o["module"]]
        actual=cost(center,sources)
        assert actual==max(routes[d]["direct"] for d in drops)
        best=min(free,key=lambda k:(cost(modules[k],sources),score(k),k))
        fixed=cost(modules[best],sources)
        swapped=min(fixed,min(cost(modules[k],sources[::-1]) for k in free))
        dynamic=flexible(side,sources,[modules[k] for k in reserved],others,fixed)
        assert 0<=dynamic<=fixed<=actual
        tail_change=leg=best_grid=triangle=""
        if run["n"]!=12 and o["type"]=="mix":
            detect=outgoing[i]
            terminal=outgoing[detect["op"]]
            assert detect["direct"]==0 and ops[terminal["op"]]["type"] in ("output","waste")
            goal=terminal["x"],terminal["y"]
            assert distance(center,goal)==terminal["direct"]
            tail_change=distance(modules[best],goal)-distance(center,goal)
            # 固定并行协议。Mix 输入落点离中心恰一格，任一液滴直达终点
            # 的距离减 1，是两段合计距离的下界。允许事后知道实际分支。
            leg=actual+terminal["direct"]
            best_grid=min(cost(p,sources)+distance(p,goal) for p in modules.values())
            triangle=max(distance(p,goal) for p in sources)-1
            assert 0<triangle<=best_grid<=leg
        yield dict(run=run["run"],op=i,type=o["type"],inputs=n,available=len(free),
                   tail_change=tail_change,leg=leg,best_grid=best_grid,triangle=triangle,
                   chosen=actual,fixed=fixed,swapped=swapped,flexible=dynamic,
                   fixed_gain=actual-fixed,swap_gain=fixed-swapped,flex_gain=fixed-dynamic)
