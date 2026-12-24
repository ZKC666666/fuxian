"""逐次核对冲突、动作与整批完成时刻，分开计算同伴到齐和其他任务的影响。"""
from collections import defaultdict
from check_impact import read, write
from check_site_replay import key
from trace_effects import near
from verify_order import FOLDER


def arrivals(row, n):
    values = list(map(int,row["arrivals"].split()))
    assert len(values)==4*n and min(values)>=0
    if row["finish"]>0:
        assert max(values[3*n:])+1==row["finish"]<=500 and min(values)>0
    else:
        assert row["finish"]==-1
    return values


def check_actions(e):
    def pos(name):
        x,y = map(int,e[name].split("/"))
        assert 0<=x<30 and 0<=y<30
        return x,y

    x,y = pos("from_a"),pos("from_b")
    a,b = pos("base_a"),pos("base_b")
    u,v = pos("alt_a"),pos("alt_b")
    assert a!=u and b!=v and a!=x and v!=y
    assert near(a,v)<2 and near(a,b)>=2 and near(u,v)>=2
    for start,other,end in ((x,y,a),(x,y,u),(y,x,b),(y,x,v)):
        assert sum(abs(i-j) for i,j in zip(start,end))<=1 and near(end,other)>=2
    return int(y==b),int(x==u)


def task(drop,n):
    return (drop-1)//2 if drop<=2*n else (drop-1)%n


def pair_ready(times,j):
    return max(times[2*j:2*j+2])


def effect(n,base,row):
    a,b = row["a"],row["b"]
    assert a!=b and 1<=min(a,b)<=max(a,b)<=4*n
    ja,jb = task(a,n),task(b,n)
    tick = row["tick"]
    wait_b,wait_a = check_actions(row)
    both = max(a,b)<=2*n
    stage = "inputs" if both else "mixed" if min(a,b)<=2*n else "downstream"
    for name,d in (("a",a),("b",b)):
        assert (row["peer_"+name]>=0)==(d<=2*n)
        assert base["times"][d-1]==0 or base["times"][d-1]>=tick
    sync = both and ja!=jb and max(0,row["dist_b"]-row["peer_b"])>max(0,row["dist_a"]-row["peer_a"])
    data = dict(layout=row["layout"],variant=row["variant"],level=row["level"],index=row["index"],
                tick=tick,a=a,b=b,stage=stage,job_a=ja,job_b=jb,wait_b=wait_b,wait_a=wait_a,
                farther=int(row["dist_b"]>row["dist_a"]),sync=int(sync),
                R=base["finish"],S=row["finish"])
    ref,test = base["times"],arrivals(row,n)
    for old,new in zip(ref,test):
        if 0<old<tick or 0<new<tick:
            assert old==new
    if min(data["R"],data["S"])<=0:
        return data
    slow,fast = (ref,test) if data["R"]>=data["S"] else (test,ref)
    last = [j for j,t in enumerate(slow[3*n:]) if t==max(slow[3*n:])]
    j = last[0]
    delta = data["R"]-data["S"]
    ready = pair_ready(ref,j)-pair_ready(test,j)
    tail = ref[3*n+j]-test[3*n+j]-ready
    slack = max(fast[3*n:])-fast[3*n+j]
    assert (ready+tail if delta>=0 else -ready-tail)-slack==abs(delta)
    data.update(gain=delta,arrive_a=ref[a-1]-test[a-1],arrive_b=ref[b-1]-test[b-1],
                ready_a=pair_ready(ref,ja)-pair_ready(test,ja),ready_b=pair_ready(ref,jb)-pair_ready(test,jb),
                last=j,ties=len(last),other_only=int(not set(last).intersection((ja,jb))),
                ready_gain=ready,tail_gain=tail,slack=slack,ready_R=pair_ready(ref,j),ready_S=pair_ready(test,j),
                end_R=ref[3*n+j],end_S=test[3*n+j])
    return data


def collect(inputs):
    bases,groups = {},defaultdict(list)
    for row in read(FOLDER/"baseline.csv"):
        k=key(row)
        assert k not in bases and row["n"]==inputs[k]["n"] and row["method"]=="R"
        assert row["competing"]>=row["choices"]+row["protected"]
        row["times"]=arrivals(row,row["n"])
        bases[k]=row
    assert bases.keys()==inputs.keys()
    seen=set()
    for row in read(FOLDER/"events.csv"):
        k=key(row)
        identity=(k,row["tick"],*sorted((row["a"],row["b"])))
        assert identity not in seen and row["method"]=="S"
        seen.add(identity)
        assert row["index"]==len(groups[k])+1 and (not groups[k] or groups[k][-1]["tick"]<=row["tick"])
        groups[k].append(effect(inputs[k]["n"],bases[k],row))
    for k,row in bases.items():
        assert len(groups[k])==row["choices"]
    # 首行即使超时也要保留后续完整样本的所有列。
    all_rows = [r for batch in groups.values() for r in batch]
    fields = max(all_rows,key=len)
    write(FOLDER/"effects.csv",[{name:r.get(name,"") for name in fields} for r in all_rows])
    return bases,groups
