"""条件命中率、跨任务时序和每份最多换一次的结果分开核算。"""
from collections import defaultdict
from random import Random
from statistics import median
from check_impact import read, write
from check_site_replay import key
from check_swap import compare
from conflict_features import screens
from matched_conflicts import matched as compare_draws
from propagation_catalog import catalog
from verify_propagation import ROOT_DIR


def bucket(gain):
    if gain>=10:
        return "save10"
    if gain<=-10:
        return "cost10"
    return "save" if gain>0 else "cost" if gain<0 else "same"


def pct(a,b):
    return round(100*a/b,3) if b else ""


def counts(label,rows):
    wins=sum(r["gain"]>=10 for r in rows)
    losses=sum(r["gain"]<=-10 for r in rows)
    return dict(group=label,total=len(rows),save10=wins,cost10=losses,
                pct_save=pct(wins,len(rows)),pct_cost=pct(losses,len(rows)),
                pct_large=pct(wins+losses,len(rows)),sum_gain=sum(r["gain"] for r in rows))


def describe(name,rows):
    data=counts(name,rows)
    for field in ("tick","active","neighbors","changed_jobs","linked_jobs","ready_delay",
                  "leader_idle","leader_motion","terminal_motion","terminal_idle"):
        data[field+"_median"]=median(r[field] for r in rows)
    data.update(inputs=sum(r["stage"]=="inputs" for r in rows),
                early=sum(r["tick"]<=20 for r in rows),
                linked=sum(r["linked_jobs"]>0 for r in rows),
                other=sum(r["other_only"] for r in rows),
                is_actor=sum(r["leader"] in (r["a"],r["b"]) for r in rows),
                direct=sum(r["hops"]==1 for r in rows),
                multiple=sum(r["hops"]>=2 for r in rows),
                other_chain=sum(r["other_only"] and r["hops"]>0 for r in rows),
                other_ready_chain=sum(r["other_only"] and r["hops"]>0 and r["ready_delay"]>0 for r in rows),
                ready_later=sum(r["ready_delay"]>0 for r in rows),
                ready10=sum(r["ready_delay"]>=10 for r in rows),
                idle_and_motion=sum(r["leader_idle"]>0 and r["leader_motion"]>0 for r in rows),
                more_idle=sum(r["leader_idle"]>0 for r in rows),
                motion_later=sum(r["leader_motion"]>0 for r in rows),
                neither_earlier=sum(max(r["arrive_a"],r["arrive_b"])<=0 for r in rows))
    return data


def contrast(rows):
    # 重抽整套几何，计算主要条件内外“大幅节省”和“大幅变化”的比例差，单位百分点。
    layout=defaultdict(lambda:[0]*6)
    for r in rows:
        group=layout[r["layout"]]
        j=0 if screens(r)["focus"] else 3
        group[j]+=1
        group[j+1]+=r["gain"]>=10
        group[j+2]+=abs(r["gain"])>=10
    strata=defaultdict(list)
    for k,vals in sorted(layout.items()):
        strata[k.split("_")[0]].append(vals)
    rng=Random(2301)
    def gap(blocks):
        a,b,c,d,e,f=map(sum,zip(*blocks))
        return 100*(b/a-e/d),100*(c/a-f/d)
    point=gap(layout.values())
    boot=[gap([v for block in strata.values() for v in rng.choices(block,k=len(block))]) for _ in range(5000)]
    summary=[]
    for i,field in enumerate(("save10","absolute10")):
        col=sorted(v[i] for v in boot)
        summary.append(dict(metric=field,gap=round(point[i],3),lo=round(col[124],3),hi=round(col[4874],3)))
    return summary


def summarize(folder):
    base={key(r):r["finish"] for r in read(folder/"baseline.csv")}
    rows=list(read(folder/"features.csv"))
    complete={(key(r),r["index"]):r for r in read(folder/"links.csv")}
    batches=defaultdict(list)
    matched=[]
    for r in rows:
        batches[key(r)].append(r)
        if min(r["R"],r["S"])<=0:
            continue
        r.update(complete.pop((key(r),r["index"])))
        matched.append(r)
    assert not complete and set(batches)<=set(base)
    print(folder.name,len(base),len(rows),len(matched))
    write(folder/"profiles.csv",[describe(label,[r for r in matched if bucket(r["gain"])==label])
                                 for label in ("save10","save","same","cost","cost10")])
    write(folder/"contrast.csv",contrast(matched))
    signals,policies=[],[]
    for rule in screens(matched[0]):
        for subset in ("all","first_pair"):
            data=[r for r in matched if subset=="all" or r["first_pair"]]
            hits=[r for r in data if screens(r)[rule]]
            row=counts(rule,hits)
            row.update(subset=subset,recall=pct(row["save10"],sum(r["gain"]>=10 for r in data)))
            signals.append(row)
        chosen=[]
        for k,t in base.items():
            first=next((r for r in batches[k] if screens(r)[rule]),None)
            chosen.append((k,t,first["S"] if first else t,first is not None))
        pairs=[(k,t,s) for k,t,s,_ in chosen]
        policies.append(dict(rule=rule,chosen=sum(hit for _,_,_,hit in chosen),
                             done=sum(s>0 for _,_,s in pairs),**compare(pairs,"propagation")))
    write(folder/"signals.csv",signals)
    write(folder/"single.csv",policies)
    write(folder/"large_gains.csv",[r for r in matched if r["gain"]>=10])
    if len(matched)==len(rows):
        compare_draws(folder,matched)
        catalog(folder)


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    for group in ("order","screen"):
        summarize(ROOT_DIR/group)
