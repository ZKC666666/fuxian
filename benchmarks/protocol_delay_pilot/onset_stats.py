"""风险集逐拍缩小；开发阶段不读取留出标签。每套布局整组重抽。"""
from collections import Counter, defaultdict
from itertools import combinations
from statistics import mean
import sys

from onset_features import OUT, FIELDS, BITS, observations, write
from stability_stats import interval
from check_impact import read

AGES = (1, 2, 3, 4)
STATES = ("clear", "single", "chain", "mixed", "fixed", "other")


def pct(x, n):
    return round(x*100/n, 3) if n else ""


def rules():
    return {sum(BITS[name] for name in fields): "+".join(fields)
            for size in (1, 2, 3) for fields in combinations(FIELDS, size)}


def lock():
    bits = rules()
    buckets = defaultdict(Counter)
    for x, length, _ in observations("look"):
        layout, age, mask = x[0], x[5], x[7]
        buckets[age][mask, layout, length>=10] += 1
    winners = []
    for age in AGES:
        labels = buckets[age]
        positives = sum(v for (_, _, y), v in labels.items() if y)
        candidates = []
        for rule, name in bits.items():
            selected = [(layout, y, v) for (m, layout, y), v in labels.items() if m & rule == rule]
            total = sum(v for _, _, v in selected)
            if total<50 or len({site for site, _, _ in selected})<6:
                continue
            hit = sum(v for _, y, v in selected if y)
            f1 = 2*hit/(total+positives)
            candidates.append((-f1, rule.bit_count(), name, rule, total, hit))
        loss, _, name, mask, total, hit = min(candidates)
        winners.append(dict(age=age,rule=name,mask=mask,candidates=len(candidates),
                            alerted=total,hit=hit,positives=positives,f1=round(-loss,5)))
    path = OUT/"rules.csv"
    if path.exists():
        assert list(read(path)) == [{**r,"f1":str(r["f1"])} for r in winners]
    else:
        write(path,winners)
    print(winners)


def describe(rows, age, name):
    n = len(rows)
    long = sum(length>=10 for _,_,length in rows)
    # 等满 age 拍后，length == age 时下一拍就动，age + 1 时下两拍的第二拍动。
    quick = sum(length<=age+1 for _,_,length in rows)
    return dict(age=age,group=name,eligible=n,quick=quick,quick_pct=pct(quick,n),
                next_step=sum(length==age for _,_,length in rows),
                long=long,long_pct=pct(long,n),very_long=sum(length>=30 for _,_,length in rows),
                at_least20=sum(length>=20 for _,_,length in rows),
                **{f:pct(sum(bool(m & bit) for _,m,_ in rows),n) for f,bit in BITS.items()})


def validate():
    chosen = {r["age"]: r for r in read(OUT/"rules.csv")}
    records, groups = defaultdict(list), defaultdict(list)
    for x, length, finish in observations("unseen26"):
        age, state, mask = x[5:]
        row = (x[0], mask, length)
        records[age].append(row)
        groups[age,state].append(row)
    reports, scores = [], []
    for age in AGES:
        data = records[age]
        reports.append(describe(data,age,"all"))
        reports.append(describe([r for r in data if r[2]<10],age,"short"))
        reports.append(describe([r for r in data if r[2]>=10],age,"long"))
        for state in STATES:
            reports.append(describe(groups[age,state],age,state))
        for name, mask in (("all",0), ("chain",BITS["linked"]), ("selected",chosen[age]["mask"])):
            by_site = defaultdict(lambda: [0,0,0])
            for site, m, length in data:
                positive, alarm = length>=10, m & mask == mask
                v = by_site[site]
                v[0] += positive
                v[1] += alarm
                v[2] += positive and alarm
            total, alerts, hits = map(sum,zip(*by_site.values()))
            p_lo,p_hi = interval(by_site,lambda y,b,h:100*h/b if b else None)
            r_lo,r_hi = interval(by_site,lambda y,b,h:100*h/y if y else None)
            scores.append(dict(age=age,rule=name,eligible=len(data),positives=total,alerted=alerts,
                               hits=hits,precision=pct(hits,alerts),recall=pct(hits,total),
                               f1=round(2*hits/(total+alerts),5),p_lo=p_lo,p_hi=p_hi,r_lo=r_lo,r_hi=r_hi))
    assert all(r["positives"]==5430 for r in scores)
    write(OUT/"prefix.csv",reports)
    write(OUT/"validation.csv",scores)


if __name__=="__main__":
    {"lock":lock,"validate":validate}[sys.argv[1]]()
