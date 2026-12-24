"""检查两条轨迹的首次分歧，仅将已有位置造成的间距限制视为严格连线。"""
from trace_effects import near, differences
from order_effects import task


def obstacles(first,second,changes,child,t):
    # 如果试图将 first 的命令搬到 second，先检查已经存在的位置，然后检查同拍目的格。
    r,s=first.routes[child-1],second.routes[child-1]
    if not (r.issued==s.issued and r.start==s.start and r.target==s.target
            and r.issued<=t<=min(r.arrival,s.arrival) and r.point(t-1)==s.point(t-1)):
        return
    goal=r.point(t)
    if goal==s.point(t):
        return
    for p,prior in changes.items():
        if p==child or prior>t:
            continue
        u,v=first.routes[p-1],second.routes[p-1]
        if not (max(u.issued,v.issued)<=t<=min(u.arrival,v.arrival)):
            continue
        for at in (t-1,t-2,t):
            if at<prior or at<max(u.issued,v.issued)-1:
                continue
            obstacle=v.point(at)
            if near(goal,obstacle)<2 and near(goal,u.point(at))>=2:
                yield (p,child,t,at,goal,obstacle)
                break


def witness_text(edge):
    p,d,t,at,(x,y),(u,v),source=edge
    return f"{p}/{d}/{t}/{at}/{x}/{y}/{u}/{v}/{source}"


def propagation(r,s,e,n):
    tick=e["tick"]
    roots={e["a"],e["b"]}
    changes=differences(r,s)
    assert min(changes.values())==tick and {d for d,t in changes.items() if t==tick}==roots
    slow,fast=(r,s) if e["gain"]>=0 else (s,r)
    last=e["last"]
    pair=[2*last+1,2*last+2]
    leader=max(pair,key=lambda d:slow.routes[d-1].arrival)
    left=slow.routes[leader-1]
    right=fast.routes[leader-1]
    ready_slow=max(slow.routes[d-1].arrival for d in pair)
    ready_fast=max(fast.routes[d-1].arrival for d in pair)
    assert left.arrival==ready_slow
    tasks={e["job_a"],e["job_b"]}
    other=sorted((t,d) for d,t in changes.items() if task(d,n) not in tasks)
    # 路径每一条边都由前一滴更早发生的变化支持。两条轨迹的角色可以逐边交换。
    chains={d:[] for d in roots}
    first_link=""
    simultaneous=0
    linked=set()
    for t,d in sorted((t,d) for d,t in changes.items() if d not in roots):
        links=[]
        for a,b,m in ((r,s,"R"),(s,r,"S")):
            for edge in obstacles(a,b,changes,d,t):
                p,_,_,at,*_=edge
                if at==t:
                    simultaneous+=1
                elif p in chains:
                    links.append(chains[p]+[edge+(m,)])
        if links:
            chains[d]=min(links,key=len)
            if task(d,n) not in tasks:
                linked.add(task(d,n))
                if not first_link:
                    first_link=witness_text(chains[d][-1])
    chain=chains.get(leader,[])
    terminal=3*n+last+1
    end_slow=slow.routes[terminal-1]
    end_fast=fast.routes[terminal-1]
    waiting=lambda route:route.path.count(".")
    moving=lambda route:len(route.path)-waiting(route)
    input_idle=waiting(left)-waiting(right)
    input_move=moving(left)-moving(right)
    partner_slack=ready_fast-right.arrival
    assert left.issued==right.issued and input_idle+input_move-partner_slack==ready_slow-ready_fast
    ops=(end_slow.issued-ready_slow)-(end_fast.issued-ready_fast)
    wait=waiting(end_slow)-waiting(end_fast)
    move=moving(end_slow)-moving(end_fast)
    assert ready_slow-ready_fast+ops+wait+move-e["slack"]==abs(e["gain"])
    return dict(first_other=other[0][0] if other else 0,other_id=other[0][1] if other else 0,
                changed_jobs=len({task(d,n) for _,d in other}), linked_jobs=len(linked),
                first_link=first_link,same_tick_checks=simultaneous,leader=leader,
                first_leader=changes.get(leader,0),hops=len(chain),chain=" ".join(map(witness_text,chain)),
                leader_idle=input_idle,leader_motion=input_move,partner_slack=partner_slack,
                ready_delay=ready_slow-ready_fast,operations=ops,terminal_idle=wait,terminal_motion=move)
