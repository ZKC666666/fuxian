"""以完整布局为抽样单位，比较线上规则和只改变一次动作的回放。"""
from collections import defaultdict
from statistics import median
from check_impact import read, write
from check_site_replay import ROOT, key
from check_slack import timing
from check_swap import compare
from wait_cases import indexed


def mechanism(r):
    if r["trigger_R"]=="immediate" and r["bfs_R"] and not r["bfs_K"] and r["move_K"]==".":
        return "immediate"
    if r["trigger_K"]=="wait" and r["bfs_K"] and not r["bfs_R"]:
        return "wait"
    return "other"


def summarize(group, rows):
    return dict(group=group, cases=len(rows), layouts=len({r["layout"] for r in rows}),
                wirings=len({(r["layout"],r["level"]) for r in rows}),
                **compare([(key(r),r["R"],r["K"]) for r in rows],"wait"),
                adjacent=sum(r["adjacent_release"] for r in rows),
                into_release=sum(r["into_release"] for r in rows),
                arrival=sum(r["arrival_gain"] for r in rows),
                first_task_last=sum(r["last"]==r["job"] for r in rows),
                no_arrival_gain=sum(r["arrival_gain"]<=0 for r in rows),
                first_earlier=sum(r["arrival_gain"]>0 for r in rows),
                first_later=sum(r["arrival_gain"]<0 for r in rows),
                input_earlier=sum(r["input_gain"]>0 for r in rows),
                other_input_agrees=sum(r["input_gain"]*r["gain"]>0 and r["last"]!=r["job"] for r in rows),
                input_later=sum(r["input_gain"]<0 for r in rows),
                output_later=sum(r["move_gain"]+r["wait_gain"]<0 for r in rows))


def diagnose(folder):
    rows = list(read(folder/"first.csv"))
    groups = defaultdict(list)
    for r in rows:
        groups[mechanism(r)].append(r)
        effect = "faster" if r["gain"]>0 else "slower" if r["gain"]<0 else "same"
        groups[effect].append(r)
    summary = [summarize("different",rows)] + [summarize(g,v) for g,v in sorted(groups.items())]
    # 按最终快慢选择过的子集不能用于估计节步率区间。
    for result in summary:
        if result["group"] in ("faster","slower","same"):
            result["lo"]=result["hi"]=""
    write(folder/"groups.csv",summary)
    features = []
    for field, minimum in (("count",4), ("nearby",2)):
        for flag in (True,False):
            subset = [r for r in rows if (r[field]>=minimum)==flag]
            features.append(summarize(f"{field}{'>=' if flag else '<'}{minimum}",subset))
    write(folder/"exploratory.csv",features)
    catalog(folder, rows)
    selected = {key(r):r for r in groups["immediate"]}
    items = []
    for s in read(folder/"single.csv"):
        r = selected.pop(key(s))
        assert (s["tick"],s["drop"])==(r["tick"],r["drop"])
        assert s["extra"] in (0,1) and s["restored"]<=s["extra"]
        items.append(dict(**s, K=r["K"], arrival_K=r["arrive_K"]))
    assert not selected
    pairs = [(key(r),r["K"],r["finish"]) for r in items]
    if pairs:
        write(folder/"isolated.csv",[dict(**compare(pairs,"wait"), restored=sum(r["restored"] for r in items),
              extra=sum(r["extra"] for r in items), arrive_earlier=sum(0<r["arrival"]<r["arrival_K"] for r in items),
              arrival_gain=sum(r["arrival_K"]-r["arrival"] for r in items if r["arrival"]>0))])


def catalog(folder, rows):
    actions = {key(r):r for r in rows}
    moves = {".":"等","U":"上","D":"下","L":"左","R":"右"}
    label = {"wait":"K 满 4 步","immediate":"R 立即绕行","other":"其他"}
    lines = ["# R 与 K 逐例核对", "",
             "箭头左边为 R，右边为 K。按整批节省步数从高到低排。首次分歧选取一滴展示，完整编号见 [first.csv](first.csv)。",
             "跟踪较慢一侧最后到达的任务，终点并列时取最小任务号，整批持平时用 R。两滴到齐为这个任务最后一滴输入到达时间。任务从 0 编号，滴从 1 编号。", "",
             "|布局 / 抽样 / 配对|首个分歧|搜索|首滴到达|跟踪任务|两滴到齐|终点到达|整批完工|省步|",
             "|---|---|---|---|---|---|---|---|---:|"]
    for pair in sorted(read(folder/"paired.csv"),key=lambda p:-p["gain"] if p["gain"]!="" else 501):
        k = key(pair)
        name = " / ".join(k)
        r = actions.get(k)
        end = f"{pair['R']} → {pair['K']}|{pair['gain']}|"
        if not r:
            reason = "轨迹相同" if pair["gain"]==0 else "超时"
            lines.append(f"|{name}|{reason}|—|—|—|—|—|{end}")
            continue
        cmd = f"第 {r['tick']} 步滴 {r['drop']} {moves[r['move_R']]} → {moves[r['move_K']]}"
        ready = [max(r['late_'+m],r['peer_'+m]) for m in "RK"]
        assert ready[0]-ready[1]==r["input_gain"]
        lines.append(f"|{name}|{cmd}|{label[mechanism(r)]}|{r['arrive_R']} → {r['arrive_K']}|"
                     f"{r['last']}|{ready[0]} → {ready[1]}|{r['terminal_R']} → {r['terminal_K']}|{end}")
    (folder/"cases.md").write_text("\n".join(lines)+"\n",encoding="utf8")


def cutoff(x):
    return x if x>0 else 500


def online(folder):
    runs = indexed(folder/"runs.csv")
    measured = {}
    clocks = {i:{m:[] for m in "RKE"} for i in range(1,4)}
    for r in read(folder/"timed.csv"):
        k,m,i = key(r),r["method"],r.pop("round")
        times = list(map(int,r.pop("cycles_ns").split()))
        assert len(times)==cutoff(r["finish"]) and min(times)>=0
        clocks[i][m].extend(times)
        assert (k,"R") in runs and r["modules"]==runs[k,"R"]["modules"]
        if m!="E":
            assert runs[k,m]["finish"]==r["finish"] and r["extra"]==0
        assert (k,m,i) not in measured
        measured[k,m,i] = r
    assert len(measured)==256*3*3
    samples = [k for k,m in runs if m=="R"]
    for k in samples:
        for m in "RKE":
            a,b,c = [measured[k,m,i] for i in range(1,4)]
            assert a==b==c
    rounds = [r for i,clock in clocks.items() for r in timing(clock,i)]
    write(folder/"replication.csv",rounds)
    totals = []
    for m in "RKE":
        rows = [measured[k,m,1] for k in samples]
        stats = {f:median(r[f] for r in rounds if r["method"]==m) for f in ("mean_us","p99_us","over_pct")}
        totals.append(dict(method=m, done=sum(r["finish"]>0 for r in rows),
                          steps=sum(cutoff(r["finish"]) for r in rows),
                          extra=sum(r["extra"] for r in rows),affected=sum(r["extra"]>0 for r in rows),**stats))
    write(folder/"summary.csv",totals)
    selected={key(r) for r in read(folder/"first.csv") if mechanism(r)=="immediate"}
    tests=[]
    for g in ("all","15","16","immediate","remaining"):
        subset = [k for k in samples if g=="all" or k[0].startswith("new"+g+"_") or
                  (g=="immediate" and k in selected) or (g=="remaining" and k not in selected)]
        for a,b in ("RK","RE","KE"):
            pairs = [(k, measured[k,a,1]["finish"],measured[k,b,1]["finish"]) for k in subset]
            tests.append(dict(group=g, ref=a, method=b, **compare(pairs,"wait")))
    write(folder/"comparison.csv",tests)


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("Assertions must be enabled")
    base = ROOT/"wait_results"
    for name in ("slack","wait"):
        diagnose(base/name)
    online(base/"wait")
