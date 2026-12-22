"""对齐完成输入和布局，保留超时与计时长尾。"""
from collections import defaultdict
from math import ceil
from pathlib import Path
from random import Random
from statistics import median
import sys

from check_impact import write
from check_preview import METHODS, validate


def held(k):
    return int(k[0].split("_")[1]) >= 40


def interval(pairs):
    # Resample whole layouts, preserving the size and pairing regime.
    layouts = defaultdict(lambda: [0,0])
    for k, base, test in pairs:
        layouts[k[0]][0] += base
        layouts[k[0]][1] += base-test
    strata = defaultdict(list)
    for name, totals in sorted(layouts.items()):
        size, index = name.split("_")
        regime = "old" if int(index)<16 else "existing" if int(index)<40 else "held"
        strata[size, regime].append(totals)
    rng = Random(20261102)
    samples = []
    for _ in range(5000):
        base = gain = 0
        for batch in strata.values():
            for total, delta in rng.choices(batch,k=len(batch)):
                base += total
                gain += delta
        if base:
            samples.append(100*gain/base)
    samples.sort()
    return round(samples[124],3),round(samples[4874],3)


def compare(label, data, ref, alt):
    pairs = []
    lost = rescued = changed = capped_gain = 0
    paired_times = {m:[] for m in (ref,alt)}
    for k, row in data.items():
        a, b = row[ref][0], row[alt][0]
        changed += a["wave"] != b["wave"]
        x, y = a["finish"], b["finish"]
        capped_gain += (500 if x<0 else x) - (500 if y<0 else y)
        lost += x > 0 and y < 0
        rescued += x < 0 and y > 0
        if x > 0 and y > 0:
            pairs.append((k,x,y))
            for m in paired_times:
                for cycles,_ in row[m][1]:
                    paired_times[m].extend(cycles)
    base = sum(x for _,x,_ in pairs)
    gain = sum(x-y for _,x,y in pairs)
    lo,hi = interval(pairs) if label in ("all","held","original") else ("","")
    return dict(group=label,method=alt,ref=ref,common=len(pairs),saved=gain,
                pct=round(100*gain/base,3),lo=lo,hi=hi,
                win=sum(x>y for _,x,y in pairs),tie=sum(x==y for _,x,y in pairs),
                loss=sum(x<y for _,x,y in pairs),lost=lost,rescued=rescued,changed_wave=changed,
                capped_gain=capped_gain,ref_us=mean_us(paired_times[ref]),alt_us=mean_us(paired_times[alt]),
                ref_over=over(paired_times[ref]),alt_over=over(paired_times[alt]))


def mean_us(values):
    return round(sum(values)/len(values)/1000,3)


def over(values):
    return round(100*sum(t>250000 for t in values)/len(values),3)


def metrics(group, data, method):
    rows = [v[method][0] for v in data.values()]
    finish = [r["finish"] for r in rows if r["finish"]>0]
    times = [s for v in data.values() for s in v[method][1]]
    cycles = sorted(t for series,_ in times for t in series)
    third = [s[2] for s,_ in times]
    placement = [p[2] for _,p in times]
    return dict(group=group,method=method,total=len(rows),done=len(finish),
                steps=sum(finish),mean_steps=round(sum(finish)/len(finish),3),
                ticks=len(cycles),us=mean_us(cycles),p99_us=cycles[ceil(.99*len(cycles))-1]/1000,
                over_pct=over(cycles),third_us=mean_us(third),third_median_us=median(third)/1000,
                place_us=mean_us(placement),third_over_pct=over(third),
                rest_over_pct=over([t for s,_ in times for i,t in enumerate(s) if i!=2]),
                ms_per_run=round(sum(cycles)/len(times)/1e6,3),
                commands=sum(r["commands"] for r in rows),waits=sum(r["waits"] for r in rows),
                previews=sum(r["previews"] for r in rows),positive=sum(r["positive"] for r in rows))


def summarize(folder):
    runs = validate(folder)
    groups = defaultdict(dict)
    for k, row in runs.items():
        n = row["A"][0]["n"]
        for name in ("all","held" if held(k) else "original",f"n{n}",f"level{k[2]}",
                     "review" if n==12 else "parallel"):
            groups[name][k] = row
    write(folder/"summary.csv",[metrics(label,data,m) for label,data in groups.items() for m in METHODS])
    contrasts = ["DE","EF","BC","BD","BE","CF","AB","AC","AD","AE","AF"]
    write(folder/"paired.csv",[compare(label,data,*pair) for label,data in groups.items() for pair in contrasts])
    write(folder/"by_input.csv",[dict(layout=k[0],variant=k[1],level=k[2],
          **{m:v[m][0]["finish"] for m in METHODS}) for k,v in runs.items()])


if __name__ == "__main__":
    summarize(Path(sys.argv[1]))
