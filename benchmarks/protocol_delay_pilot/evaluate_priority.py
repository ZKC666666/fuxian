"""按布局等权比较四种评分。先生成分数，再从独立文件接入延迟标签。"""
import csv
from collections import Counter, defaultdict
from itertools import product
from pathlib import Path
from random import Random
from statistics import mean
import sys

METHODS = ("A", "B", "C", "D", "fixed")


def read(path):
    with path.open(encoding="utf-8", newline="") as f:
        yield from csv.DictReader(f)


def save(path, rows):
    with path.open("w", encoding="utf-8", newline="") as f:
        w = csv.DictWriter(f, fieldnames=rows[0], lineterminator="\n")
        w.writeheader()
        w.writerows(rows)


def key(row):
    return row["layout"], row["variant"]


def group(rows, by):
    out = defaultdict(list)
    for r in rows:
        out[by(r)].append(r)
    return out


def footprint(ports):
    return tuple(sorted(p.split("=")[-1] for p in ports.split()))


def load(folder):
    old = folder.name == "archive"
    inputs = list(read(folder/"inputs.csv"))
    info = {key(r): r for r in inputs}
    assert len(info) == len(inputs)
    if old:
        histories = {key(r):r for r in read(Path("impact_results/runs.csv"))
                     if r["method"]=="ordered" and r["pause"]=="0"}
        assert info.keys()==histories.keys()
        for i, r in info.items():
            assert all(r[k]==histories[i][k] for k in ("outcomes","finish","n"))
    raw = list(read(folder/"scores.csv"))
    scores = {(key(r),r["drop"]):r for r in raw}
    assert len(scores)==len(raw)
    successful = {i for i,r in info.items() if int(r["finish"])>0}
    assert {i for i,d in scores} == successful
    for (i,d), s in scores.items():
        assert int(s["step"]) <= int(info[i]["finish"])
        assert 0<=float(s["D"])<=5 and 0<=float(s["fixed"])<=5
        assert int(s["C"])>int(s["A"])>0 and int(s["B"])>=0
    paired = 0
    for layout, variants in group(inputs,lambda r:r["layout"]).items():
        first = []
        for r in variants:
            if key(r) not in successful:
                continue
            initial = {d:tuple(t[k] for k in METHODS) for (i,d),t in scores.items()
                       if i==key(r) and int(t["step"])==3}
            assert initial
            if first:
                assert initial == first[0], ("branch leakage",layout)
                paired += 1
            first.append(initial)
    labels = list(read(Path("impact_results/effects.csv") if old else folder/"labels.csv"))
    expected = Counter((i,d,k) for i,d in scores for k in (1,5,10))
    assert expected == Counter((key(r),r["drop"],int(r["pause"])) for r in labels)
    samples = []
    for label in labels:
        i, d = key(label),label["drop"]
        base = int(info[i]["finish"])
        result = int(label["finish"])
        assert base>0 and 0<int(label["withheld"])<=int(label["pause"])
        s = scores[i,d]
        if old:
            assert s["step"]==label["at"] and (result<0 or result-base==int(label["protocol_delta"]))
        samples.append(dict(**s, size=info[i]["n"], pause=int(label["pause"]),
                            timeout=result<0, slower=result>base))
    coverage = dict(sample=folder.name,layouts=len({i[0] for i in info}),
                    usable_layouts=len({i[0] for i in successful}),inputs=len(inputs),
                    baselines=len(successful),failed=len(info)-len(successful),
                    paired_first=paired,routes=len(scores),trials=len(labels),
                    timeout=sum(s["timeout"] for s in samples))
    return inputs, samples, coverage


def metrics(rows, method):
    scored=[(round(float(s[method]),10),s["slower"] or s["timeout"]) for s in rows]
    pos=[x for x,y in scored if y]
    neg=[x for x,y in scored if not y]
    assert pos and neg
    auc=mean(1 if p>n else .5 if p==n else 0 for p,n in product(pos,neg))
    best=max(x for x,y in scored)
    hit=mean(y for x,y in scored if x==best)
    return auc,hit,len(pos)/len(rows),float(best==min(x for x,y in scored))


def evaluate(samples, split, scope, pause, count_timeout):
    chosen=[r for r in samples if r["pause"]==pause and (count_timeout or not r["timeout"])]
    sets=group(chosen,lambda r:(*key(r),r["step"] if scope=="tick" else "*"))
    valid={k:v for k,v in sets.items() if len({r["slower"] or r["timeout"] for r in v})==2}
    if not valid:
        return [],[]
    summary, detail=[],[]
    for method in METHODS:
        per_input=defaultdict(list)
        for (layout,variant,t),rows in valid.items():
            per_input[layout,variant].append(metrics(rows,method))
        per_layout=defaultdict(list)
        for (layout,variant),values in per_input.items():
            per_layout[layout].append(tuple(map(mean,zip(*values))))
        values=[]
        meta=dict(sample=split,scope=scope,pause=pause,timeout_positive=int(count_timeout),method=method)
        for layout,v in per_layout.items():
            scores=tuple(map(mean,zip(*v)))
            values.append(scores)
            detail.append(dict(**meta,layout=layout,auc=scores[0],hit=scores[1]))
        auc,hit,chance,tied=map(mean,zip(*values))
        summary.append(dict(**meta,layouts=len(values),inputs=len(per_input),sets=len(valid),
                            candidates=sum(map(len,valid.values())),eligible=len(chosen),
                            auc=round(auc,6),hit=round(hit,6),chance=round(chance,6),all_tied=round(tied,6)))
    return summary,detail


def paired_comparison(detail):
    """以整个物理布局为重采样单位，保留同一布局下各次运行之间的相关性。"""
    rows = [r for r in detail if r["sample"]=="new" and r["pause"]==5
            and not r["timeout_positive"]]
    result = []
    for scope,metric in product(("tick","input"),("auc","hit")):
        layouts = group([r for r in rows if r["scope"]==scope],lambda r:r["layout"])
        values = [{r["method"]:r[metric] for r in layouts[k]} for k in sorted(layouts)]
        for method in ("A","B","C","fixed"):
            diff = [v["D"]-v[method] for v in values]
            n = len(diff)
            rand = Random(20261217)
            draws = sorted(sum(rand.choices(diff,k=n))/n for _ in range(10000))
            wins = sum(d>1e-10 for d in diff)
            losses = sum(d< -1e-10 for d in diff)
            result.append(dict(scope=scope,metric=metric,against=method,layouts=n,
                               wins=wins,ties=n-wins-losses,losses=losses,
                               delta=round(mean(diff),6),low=round(draws[249],6),
                               high=round(draws[9749],6)))
    return result


def main(root):
    samples, coverage, results, detail=[],[],[],[]
    known={footprint(r["ports"]) for file in Path("survey").glob("*/inputs.csv") for r in read(file)}
    new_ports={}
    for folder in ("archive","new9","new15","new25","new12"):
        inputs, data, counts=load(root/folder)
        coverage.append(counts)
        if folder=="archive":
            known.update(footprint(r["ports"]) for r in inputs)
            samples.append(("archive",data))
            continue
        assert counts["layouts"]==8
        for r in inputs:
            fp=footprint(r["ports"])
            assert fp not in known
            assert new_ports.setdefault(r["layout"],fp)==fp
            points=[tuple(map(int,p.split("/"))) for p in fp]
            assert len(points)==2*int(r["n"])
            for i,(x,y) in enumerate(points):
                assert all(max(abs(x-u),abs(y-v))>=2 for u,v in points[:i])
        samples.append((folder,data))
    assert len(set(new_ports.values()))==len(new_ports)==32
    samples.append(("parallel",[r for _,data in samples[1:4] for r in data]))
    samples.append(("new",[r for _,data in samples[1:5] for r in data]))
    fresh = samples[-1][1]
    stages = []
    for name,initial in (("initial",True),("later",False)):
        subset = [r for r in fresh if (int(r["step"])==3)==initial]
        stats,_ = evaluate(subset,name,"tick",5,False)
        stages.extend(stats)
    save(root/"stages.csv",stages)
    for split,data in samples:
        for scope,k,to in product(("tick","input"),(5,1,10),(False,True)):
            stats,layouts=evaluate(data,split,scope,k,to)
            results.extend(stats)
            detail.extend(layouts)
    save(root/"coverage.csv",coverage)
    save(root/"summary.csv",results)
    save(root/"layout_scores.csv",detail)
    save(root/"paired.csv",paired_comparison(detail))
    print("Verified archive and 32 unseen layouts. No duplicate footprints.")


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("请勿禁用验证断言")
    main(Path(sys.argv[1]))
