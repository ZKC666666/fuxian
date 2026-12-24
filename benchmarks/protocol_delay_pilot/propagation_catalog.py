"""把达到 10 步的样本及可核对的间距证据写成中文索引。"""
from check_impact import read
from check_site_replay import key
from trace_effects import Route, near


def verify_chain(record,base,test):
    parent_set={record["a"],record["b"]}
    previous=record["tick"]
    for item in record["chain"].split():
        p,d,t,at,x,y,u,v,source=item.split("/")
        p,d,t,at,x,y,u,v=map(int,(p,d,t,at,x,y,u,v))
        assert p in parent_set and previous<=at<t and t-at<=2
        parent_set={d}
        previous=t
        src,dst=(base,test) if source=="R" else (test,base)
        assert src[d].point(t)==(x,y) and dst[p].point(at)==(u,v)
        assert src[d].point(t-1)==dst[d].point(t-1) and src[d].point(t)!=dst[d].point(t)
        assert near((x,y),(u,v))<2<=near((x,y),src[p].point(at))
    assert not record["chain"] or record["leader"] in parent_set


def catalog(folder):
    rows=list(read(folder/"large_gains.csv"))
    index={(key(r),r["index"]):r for r in rows if r["chain"]}
    for r in read(folder/"paths.csv"):
        event=key(r),r["index"]
        if r["index"]==0 or event in index:
            paths={i:Route.decode(x) for i,x in enumerate(r["routes"].split(),1)}
            if r["index"]==0:
                base=paths
            else:
                verify_chain(index.pop(event),base,paths)
    assert not index
    lines=["# 至少节省 10 步的冲突", "",
           "R 为原策略，S 为换一次先后。A → B 表示从 A 先走改为 B 先走。跟踪 R 最晚到终点的任务，并列取最小任务号。任务从 0 编号，滴从 1 编号。",
           "连线只表示在后一滴首次出现动作差异时，照搬另一条轨迹的动作会违反已存在的位置约束。空白用横线表示，不能据此推断没有影响。详见 [坐标明细](large_gains.csv)。", "",
           "|布局 / 抽样 / 配对 / 现场|控制步|A → B|通往较晚到达输入滴的连线|任务|两滴到齐 R → S|整批 R → S|省步|",
           "|---|---:|---|---|---:|---|---|---:|"]
    for r in sorted(rows,key=lambda z:-z["gain"]):
        name=" / ".join(key(r))+f" / {r['index']}"
        hops=[w.split("/") for w in r["chain"].split()]
        path="—"
        if hops:
            path=" → ".join([hops[0][0]]+[h[1] for h in hops])
        elif r["leader"] in (r["a"],r["b"]):
            path=f"当事滴 {r['leader']}"
        lines.append(f"|{name}|{r['tick']}|{r['a']} → {r['b']}|{path}|{r['last']}|"
                     f"{r['ready_R']} → {r['ready_S']}|{r['R']} → {r['S']}|{r['gain']}|")
    (folder/"catalog.md").write_text("\n".join(lines)+"\n",encoding="utf8")
