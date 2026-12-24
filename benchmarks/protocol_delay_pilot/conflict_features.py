"""只看本拍的可选动作、起点和当前目标。在线特征不读动作后的输运时间。"""
from trace_effects import near


def point(raw):
    return tuple(map(int,raw.split("/")))


def toward(pos, goal):
    x,y = pos
    u,v = goal
    if x!=u:
        yield (x+1 if x<u else x-1,y)
    if y!=v:
        yield (x,y+1 if y<v else y-1)


def features(e, n, current):
    a,b=e["a"],e["b"]
    for d,field in ((a,"a"),(b,"b")):
        here,target=current[d]
        assert here==point(e["from_"+field])
        assert sum(abs(x-y) for x,y in zip(here,target))==e["dist_"+field]
        if d<=2*n:
            peer=((d-1)^1)+1
            x,y=current.get(peer,((0,0),(0,0)))
            assert sum(abs(u-v) for u,v in zip(x,y))==e["peer_"+field]
    base=[point(e["base_a"]),point(e["base_b"])]
    alt=[point(e["alt_a"]),point(e["alt_b"])]
    neighbors=covered_r=covered_s=0
    for d,(origin,goal) in current.items():
        if d in (a,b):
            continue
        # A third droplet beyond radius three cannot reach either footprint in one step.
        if min(near(origin,current[a][0]),near(origin,current[b][0]))>3:
            continue
        neighbors+=1
        for q in toward(origin,goal):
            covered_r+=int(any(near(q,p)<2 for p in base))
            covered_s+=int(any(near(q,p)<2 for p in alt))
    return dict(active=len(current),neighbors=neighbors,covered_R=covered_r,covered_S=covered_s)


def screens(row):
    inputs=row["stage"]=="inputs"
    early=row["tick"]<=20
    dense=row["neighbors"]>=2
    clear=row["covered_S"]<row["covered_R"]
    sync=bool(row["sync"])
    focus=inputs and early
    return dict(all=True, inputs=inputs,early=early, dense=dense, exchange=row["wait_a"] and row["wait_b"],
                sync=sync, clear=clear, focus=focus, focus_dense=focus and dense,
                focus_clear=focus and clear,focus_sync=focus and sync)
