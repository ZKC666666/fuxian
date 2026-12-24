"""事件按现场报告，策略按每份输入至多一次计算，布局为重抽单位。"""
from statistics import mean
from check_impact import write
from check_swap import compare, wins
from order_effects import collect
from order_draws import matched_draws, reuse
from verify_order import FOLDER, verify_order


def capped(t):
    return 500 if t<0 else t


def event_summary(label, rows):
    done = [r for r in rows if "gain" in r]
    diff = [r for r in done if r["gain"]]
    released = [r for r in done if r["arrive_b"]>0]
    return dict(group=label, total=len(rows), common=len(done),
                **wins([(None,r["R"],r["S"]) for r in rows]),
                gain5=sum(r["gain"]>=5 for r in done), loss5=sum(r["gain"]<=-5 for r in done),
                gain10=sum(r["gain"]>=10 for r in done), loss10=sum(r["gain"]<=-10 for r in done),
                best=max((r["gain"] for r in done),default=0),
                worst=min((r["gain"] for r in done),default=0),
                other_last=sum(r["other_only"] for r in diff),
                ready_aligned=sum(r["gain"]*r["ready_gain"]>0 for r in diff),
                b_earlier=len(released), b_earlier_faster=sum(r["gain"]>0 for r in released),
                b_earlier_slower=sum(r["gain"]<0 for r in released),
                b_earlier_same=sum(r["gain"]==0 for r in released))


def select(rows,ref):
    # 列表按步号、PIBT 的两层遍历顺序排列。在线可见组只读首次命中的当前字段。
    options = [(0,ref)] + [(r["index"],r["S"]) for r in rows]
    choices = dict(first=options[1] if rows else options[0])
    for rule in ("farther","sync"):
        choices[rule] = next(((r["index"],r["S"]) for r in rows if r[rule]),options[0])
    choices["best"] = min(options,key=lambda x:(capped(x[1]),x[1]<0))
    choices["worst"] = max(options,key=lambda x:(capped(x[1]),x[1]<0))
    return choices


def inputs_summary(bases,groups):
    results = []
    for k,base in bases.items():
        rows = groups[k]
        ref = base["finish"]
        panel = 1 if int(k[0].split("_")[1]) < 24016 else 2
        row = dict(layout=k[0],variant=k[1],level=k[2],n=base["n"],panel=panel,R=ref,
                   competing=base["competing"],protected=base["protected"],count=len(rows),
                   ticks=len({r["tick"] for r in rows}),
                   random=mean(capped(r["S"]) for r in rows) if rows else capped(ref),
                   any_gain=int(any(r.get("gain",0)>0 for r in rows)),
                   any_loss=int(any(r.get("gain",0)<0 for r in rows)))
        for rule,(index,t) in select(rows,ref).items():
            row[rule]=t
            row[rule+"_index"]=index
        results.append(row)
    write(FOLDER/"inputs.csv",results)
    return results


def policy(label, rows, rule):
    pairs = [((r["layout"],r["variant"],r["level"]),r["R"],r[rule]) for r in rows]
    base = sum(capped(a) for _,a,_ in pairs)
    steps = sum(capped(b) for _,_,b in pairs)
    return dict(group=label,method=rule,inputs=len(rows),
                chosen=sum(r[rule+"_index"]>0 for r in rows),done=sum(b>0 for _,_,b in pairs),
                base_capped=base,steps_capped=steps,**compare(pairs,"order"))


def coverage(label,rows):
    ref = sum(capped(r["R"]) for r in rows)
    random = sum(r["random"] for r in rows)
    return dict(group=label,inputs=len(rows),baseline_done=sum(r["R"]>0 for r in rows),
                competing=sum(r["competing"] for r in rows),protected=sum(r["protected"] for r in rows),
                exposed=sum(r["count"]>0 for r in rows),events=sum(r["count"] for r in rows),
                ticks=sum(r["ticks"] for r in rows),benefit=sum(r["any_gain"] for r in rows),
                harm=sum(r["any_loss"] for r in rows),
                both=sum(r["any_gain"]*r["any_loss"] for r in rows),
                gain5=sum(r["R"]-r["best"]>=5 and r["best"]>0 for r in rows),
                gain10=sum(r["R"]-r["best"]>=10 and r["best"]>0 for r in rows),
                base=ref,random_steps=round(random,3),random_pct=round(100*(1-random/ref),4))


def main():
    bases,groups = collect(verify_order())
    inputs = inputs_summary(bases,groups)
    subsets = {"all":inputs}
    for field in ("panel","n","level"):
        for value in sorted({r[field] for r in inputs}):
            subsets[f"{field}_{value}"]=[r for r in inputs if r[field]==value]
    write(FOLDER/"coverage.csv",[coverage(g,v) for g,v in subsets.items()])
    write(FOLDER/"policies.csv",[policy(g,v,m) for g,v in subsets.items()
                                for m in ("first","farther","sync","best","worst")])
    all_rows,first_pair = [],[]
    for batch in groups.values():
        seen=set()
        for r in batch:
            all_rows.append(r)
            pair=tuple(sorted((r["a"],r["b"])))
            if pair not in seen:
                first_pair.append(r)
                seen.add(pair)
    summaries = [event_summary("all",all_rows),event_summary("first_pair",first_pair)]
    for stage in ("inputs","mixed","downstream"):
        summaries.append(event_summary(stage,[r for r in all_rows if r["stage"]==stage]))
    summaries.append(event_summary("wait_exchange",[r for r in all_rows if r["wait_a"] and r["wait_b"]]))
    write(FOLDER/"impact.csv",summaries)
    early = matched_draws(bases)
    if all(min(r["R"],r["S"])>0 for r in all_rows) and all(b["finish"]>0 for b in bases.values()):
        reuse(bases,early)
    print("Verified",len(inputs),"inputs and",len(all_rows),"single interventions")


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("Assertions must be enabled")
    main()
