"""复算首批距离选址、换位和几何拥堵分数，核查预演及简化消融。"""
from argparse import ArgumentParser
from collections import defaultdict
from itertools import islice
from pathlib import Path
from statistics import mean

from check_impact import read, write
from check_site_replay import ROOT, key, ports
from site_audit import cost, distance, grid
from check_swap import load_batch, wins
from verify_swap import verify


def check_geometry(sample,folder,r):
    n=sample["n"]
    side=30 if n<=12 or folder=="dense" else 60
    locations=grid(side)
    boundary=ports(sample)
    sources=[[boundary[f"dispense_{leg}_{i}" if n==12 else f"source_{i}_{leg}"]
              for leg in "ab"] for i in range(n)]
    dist=[{j:cost(p,src) for j,p in locations.items()} for src in sources]
    available=set(locations)
    base=r["base"]
    for i,j in enumerate(base):
        a,b=sources[i]
        def rank(m):
            x,y=locations[m]
            return dist[i][m],(2*x-a[0]-b[0])**2+(2*y-a[1]-b[1])**2,m
        assert j==min(available,key=rank)
        available.remove(j)

    def tail(j):
        p=locations[j]
        waste=distance(p,(0,side-1))
        if n==12:
            return waste+1
        return 7*distance(p,(side-1,0))+3*waste

    def bounds(sites):
        lengths=[dist[i][j] for i,j in enumerate(sites)]
        return max(10*t+tail(j) for t,j in zip(lengths,sites)),sum(lengths),min(lengths)

    initial,total,h=bounds(base)
    options=[(initial,-1,-1)]
    for i in range(n):
        for j in range(i+1,n):
            tmp=list(base)
            tmp[i],tmp[j]=tmp[j],tmp[i]
            score,length,_=bounds(tmp)
            if length<=total:
                options.append((score,i,j))
    best,i,j=min(options)
    assert (i,j)==(r["i"],r["j"]) and best==bounds(r["swap"])[0]
    depth=min(12,h,bounds(r["swap"])[2])

    def congestion(sites):
        paths=[]
        for k,j in enumerate(sites):
            x,y=locations[j]
            for start,target in zip(sources[k],((x-1,y),(x+1,y))):
                a,b=start
                route=[start]
                while (a,b)!=target:
                    if a!=target[0]:
                        a+=1 if a<target[0] else -1
                    else:
                        b+=1 if b<target[1] else -1
                    route.append((a,b))
                paths.append(route)
        def near(p,q):
            return max(abs(x-y) for x,y in zip(p,q))<2
        arrivals=[]
        for idx,path in enumerate(paths):
            length=len(path)-1
            for t in range(1,min(depth+1,len(path))):
                if any(near(path[t],other[min(tick,len(other)-1)])
                       for peer,other in enumerate(paths) if peer!=idx for tick in (t-1,t)):
                    length+=1
            arrivals.append(length)
        return max(10*max(arrivals[2*k:2*k+2])+tail(j) for k,j in enumerate(sites))
    if i<0:
        return None
    return depth,congestion(base),congestion(r["swap"])


def audit(folder):
    rows=load_batch(folder)
    inputs={key(r):r for r in read(folder/"inputs.csv")}
    signals={}
    stable={}
    for r in read(folder/"signals.csv"):
        k,m=key(r),r["method"]
        assert m in "CDX" and (k,m) not in signals
        assert r["accepted"]==(r["alternative"]<r["original"])
        assert r["transfers"]>=r["applied"]>=0
        if m!="X":
            assert rows[k][m]["accept"]==r["accepted"]
        if m=="X":
            assert r["transfers"]==0
        values={name:v for name,v in r.items() if name!="variant"}
        assert stable.setdefault((k[0],k[2],m),values)==values
        signals[k,m]=r
    checked={}
    result=[]
    for k,block in rows.items():
        pair=k[0],k[2]
        a,b=block["A"],block["B"]
        if pair not in checked:
            checked[pair]=check_geometry(inputs[k],folder.name,a)
        if not a["eligible"]:
            assert checked[pair] is None
            continue
        c,d,x=(signals[k,m] for m in "CDX")
        assert checked[pair]==(c["depth"],c["original"],c["alternative"])
        assert c["depth"]==d["depth"]==x["depth"]
        item=dict(group=folder.name,layout=k[0],variant=k[1],level=k[2],
                  A=a["finish"],B=b["finish"],C=block["C"]["finish"],D=block["D"]["finish"],
                  X=block["AB"[x["accepted"]]]["finish"],ca=c["accepted"],da=d["accepted"],
                  xa=x["accepted"],depth=d["depth"],pibt=d["pibt_steps"],transfers=d["transfers"],
                  applied=d["applied"],core=d["inheritances"],backtrack=d["backtracks"],bfs=d["searches"],
                  diff_score=int((d["original"],d["alternative"])!=(x["original"],x["alternative"])))
        for m in "BCD":
            item[m+"_ns"]=block[m]["plan_ns"]
        result.append(item)
    assert len(signals)==3*len(result)
    write(folder/"audit.csv",result)
    return result


def summary(name,items):
    rows=[]
    for m in "BCDX":
        # Compare choices on exactly the same eligible inputs.
        pairs=[(i,t["A"],t[m]) for i,t in enumerate(items)]
        common=[(a,b) for i,a,b in pairs if a>0 and b>0]
        trials=[t for t in items if m!="X" and t[m+"_ns"]>250000]
        rows.append(dict(group=name,method=m,eligible=len(items),
            mean_plan_us=round(mean(t[m+"_ns"] for t in items)/1000,3) if m!="X" else "",
            over=len(trials) if m!="X" else "",
            base=sum(a for a,b in common),saved=sum(a-b for a,b in common),
            **wins(pairs)))
    return rows


def outcomes_by_wiring(rows):
    """同一配对的四份分支中，换位是否既有收益也有损失。"""
    grouped=defaultdict(list)
    for r in rows:
        grouped[r["group"],r["layout"],r["level"]].append(r)
    for (group,layout,level),items in grouped.items():
        items.sort(key=lambda t:t["variant"])
        assert [t["variant"] for t in items]==[f"draw{i}" for i in range(4)]
        common=[t["A"]-t["B"] for t in items if min(t["A"],t["B"])>0]
        yield dict(group=group,layout=layout,level=level,common=len(common),
                   **{t["variant"]:t["A"]-t["B"] if min(t["A"],t["B"])>0 else "" for t in items},
                   both_signs=int(bool(common) and min(common)<0<max(common)),
                   C=items[0]["ca"],D=items[0]["da"],X=items[0]["xa"])


def historical(path):
    return [r for r in read(path) if
            (r["layout"],r["level"],r["op"],r["task"])==("new12_25",2,18,"check_5")
            and r["variant"] in ("draw0","draw1") and r["rank"] in (0,3)]


def check_repeat(root, folder):
    def without_time(rows):
        return [{k:v for k,v in r.items() if not k.endswith("_ns")} for r in rows]
    for name in ("runs.csv","signals.csv"):
        repeat=without_time(read(folder/name))
        # smoke 是 dense 最前面的 8 个输入，信号只对有候选的输入记录。
        dense=read(root/"dense"/name)
        if name=="runs.csv":
            assert len(repeat)==32
            keys={key(r) for r in repeat}
            assert len(keys)==8
            assert repeat==without_time(islice(dense,32))
        else:
            assert repeat==without_time(r for r in dense if key(r) in keys)
    print("Repeated 8 inputs: identical non-timing fields and preview signals.")


if __name__=="__main__":
    parser=ArgumentParser(description=__doc__)
    parser.add_argument("root",type=Path)
    parser.add_argument("--historical",type=Path,help="原实验回放得到的 options.csv")
    parser.add_argument("--smoke",type=Path,help="8 个输入的复跑目录")
    args=parser.parse_args()
    root=args.root
    verify(root)
    if args.historical:
        hist=historical(args.historical)
        assert len(hist)==4 and hist==historical(ROOT/"site_results"/"options.csv")
        write(root/"historical.csv",hist)
        print("Four historical rows match the archive.")
    if args.smoke:
        check_repeat(root,args.smoke)
    all_items=[]
    reports=[]
    for name in ("normal","stress","dense"):
        items=audit(root/name)
        reports+=summary(name,items)
        all_items+=items
    reports+=summary("all",all_items)
    write(root/"eligible.csv",reports)
    write(root/"by_wiring.csv",list(outcomes_by_wiring(all_items)))
    write(root/"signal_summary.csv",[dict(group=name,eligible=len(rows),
          steps=sum(r["pibt"] for r in rows),transfers=sum(r["transfers"] for r in rows),
          applied=sum(r["applied"] for r in rows),native=sum(r["core"] for r in rows),
          backtracks=sum(r["backtrack"] for r in rows),searches=sum(r["bfs"] for r in rows),
          scores_changed=sum(r["diff_score"] for r in rows),
          decisions_changed=sum(r["da"]!=r["xa"] for r in rows),
          diff_C_D=sum(r["ca"]!=r["da"] for r in rows),
          saved_D_vs_X=sum(r["X"]-r["D"] for r in rows if min(r["X"],r["D"])>0),
          **wins([(i,r["X"],r["D"]) for i,r in enumerate(rows)]))
          for name in ("normal","stress","dense","all")
          for rows in [[r for r in all_items if name=="all" or r["group"]==name]]])
    print("Verified exchange candidates, C scores and branch-independent decisions.")
