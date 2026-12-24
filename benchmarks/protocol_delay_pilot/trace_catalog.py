"""把逐条记录转成可以直接阅读的反转案例与阶段分解。"""
from pathlib import Path
import sys

from check_impact import read, write
from trace_effects import load_history


def explain(r,runs):
    layout,level,j,m = (r[p] for p in ("layout","level","flip","method"))
    a,b = runs[layout,level,-1,m],runs[layout,level,j,m]
    fast,slow = (a,b) if a.finish<b.finish else (b,a)
    way = "原分支" if slow is a else "翻转后"
    task = r["final"]
    d,t = r["first_id"],r["first_other"]
    first = f"第 {t} 步液滴 {d} 首先出现动作或下发时刻差异" if t else "其余液滴没有指令差异"
    if d and sum(int(x.split("/")[0])==t and int(x.split("/")[1])!=r["source"]
                 for x in r["first_changes"].split())>1:
        first += "（同拍多滴变化，列最小编号）"
    final = "、".join(map(str,slow.last))
    u,v = fast.stage(task),slow.stage(task)
    j0,j1 = (2*task+1,2*task+2)
    detail = []
    for drop in (j0,j1):
        x,y = fast.routes[drop-1],slow.routes[drop-1]
        detail.append(f"滴 {drop} 到达步 {x.arrival}→{y.arrival}")
    reset = " 检出等待计数清零与 BFS 时机变化的线索。" if r["late_reset"] else ""
    route = "反向" if level=="reverse" else "随机"
    return [
        f"**{layout}，{route}配对，改变任务 {j}**　A 与 B 的步数差为 {r['before']:+} → {r['after']:+}。",
        f"- 跟踪 {m} 组。第 {r['reveal']} 步揭晓，改向液滴 {r['source']}。{first}。",
        f"- {way}更慢。最晚到达的任务为 {final}。跟踪任务 {task}，{'，'.join(detail)}。"
        f"检测结束步 {sum(u[:2])}→{sum(v[:2])}，末段移动 {u[2]}→{v[2]}，等待 {u[3]}→{v[3]}。{reset}",
        f"- 完工 {fast.finish}→{slow.finish}。输入到齐 {r['input_delta']:+}，到齐后至检测结束 {r['ops_delta']:+}，"
        f"末段移动 {r['move_delta']:+}，末段等待 {r['idle_delta']:+}，扣除原有余量 {r['slack']}，净延后 {r['gap']} 步。"
    ]


def catalog(root):
    runs = load_history(root)
    rows = list(read(root/"reversals.csv"))
    arms = {(r["layout"],r["level"],r["flip"],r["method"]):r for r in read(root/"arms.csv")}
    lines = ["# 87 次反转逐例追踪","","[返回实验报告](../README.md) · [两种选址的全部差异](arms.csv) · [原始轨迹](history.csv)","",
             "任务从 0 开始编号，液滴从 1 开始编号。A 为顺序选址，B 为换位。先按原分支→翻转后列出 A、B 完工步数及差值，正数表示 B 更快。随后选择完工变化绝对值较大的组，并列取 A。组内按快轨迹→慢轨迹列出明细。时间顺序不能单独证明阻挡关系。","","## 目录",""]
    lines.extend(f"- [{i:02} · {r['layout']} · {r['level']} · 任务 {r['flip']}](#case-{i:02})  "
                 for i,r in enumerate(rows,1))
    counts = {}
    for i,r in enumerate(rows,1):
        key = (r["layout"],r["level"],r["flip"])
        pair = [arms[(*key,m)] for m in "AB"]
        assert r["gap"]==max(v["gap"] for v in pair)
        assert r["gap"]==r["detect_delta"]+r["move_delta"]+r["idle_delta"]-r["slack"]
        cause = "self" if r["flip"]==r["final"] else "peer"
        p = "both" if r["detect_delta"]>0 and r["move_delta"]+r["idle_delta"]>0 else (
            "early" if r["detect_delta"]>0 else "late")
        counts[cause,p] = counts.get((cause,p),0)+1
        lines.extend(["",f"## Case {i:02}","",
                      "　".join(f"{v['method']} {v['orig']}→{v['changed']} 步" for v in pair),"",
                      *explain(r,runs)])
    write(root/"stages.csv",[dict(last=c,**{p:counts.get((c,p),0) for p in ("both","early","late")})
                             for c in ("self","peer")])
    (root/"catalog.md").write_text("\n".join(line.rstrip() for line in lines)+"\n",encoding="utf-8")


if __name__=="__main__":
    catalog(Path(sys.argv[1]))
