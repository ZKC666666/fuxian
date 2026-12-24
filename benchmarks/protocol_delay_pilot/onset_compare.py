"""逐个核实锁定现场，先计算同现场差值，再按观察时点及当时状态汇总。"""
from collections import defaultdict
from check_impact import read, write
from wait_cohort import runs, segments, interval
from onset_features import OUT, BITS, frame, feature
from onset_stats import AGES, STATES

KEY = ("layout", "level", "draw", "id", "start", "age")
TIMES = ("resume", "arrival", "finish")


def key(row):
    return tuple(row[f] for f in KEY)


def audited_sites():
    manifest = list(read(OUT/"sample.csv"))
    samples = {key(r): r for r in manifest}
    assert len(samples) == len(manifest) == 2740
    arms = defaultdict(dict)
    for i in range(4):
        for row in read(OUT/f"arms_{i}.csv"):
            k, a = key(row), row["arm"]
            assert row["state"] == samples[k]["state"] and a not in arms[k]
            arms[k][a] = row
    assert set(arms) == set(samples)
    for origin, finish, _, rows in runs("unseen26"):
        if origin[2] not in (0, 16):
            continue
        for d, (issued, arrival, codes) in rows.items():
            for i, length in segments(codes):
                start = issued+i
                for age in range(1, min(length,4)+1):
                    k = (*origin,d,start,age)
                    if k not in samples:
                        continue
                    point = samples.pop(k)
                    assert feature([frame(rows,d,start+j) for j in range(age)]) == (point["state"],point["mask"])
                    assert set(arms[k]) == {"R","S","J"}
                    baseline = (start+length, arrival, finish)
                    for a, r in arms[k].items():
                        assert start+age <= r["resume"] <= r["arrival"] <= r["finish"]
                        assert 0 <= r["changed"] <= r["steps"] <= 4*r["offered"] <= 4
                        if a=="R" or age==length:
                            assert not r["offered"]
                        if not r["changed"]:
                            assert tuple(r[t] for t in TIMES) == baseline
                    yield point, arms.pop(k)
    assert not samples and not arms


def compare(site, arms, rule):
    base = arms["R"]
    length = base["resume"]-site["start"]
    row = dict(**site, length=length, quick=int(length<=site["age"]+1),
               still=int(length>site["age"]), selected=int(site["mask"] & rule == rule),
               **{t:base[t] for t in TIMES})
    for a in ("S","J"):
        trial = arms[a]
        gains = [base[t]-trial[t] for t in TIMES]
        for t, gain in zip(TIMES,gains):
            row[a+"_"+t] = gain
        row[a+"_offered"] = trial["offered"]
        row[a+"_changed"] = int(trial["changed"]>0)
        row[a+"_strict"] = int(min(gains)>0)
    row["peer"] = arms["J"]["peer"]
    return row


def summarize(age, group, rows):
    def total(field):
        return sum(r[field] for r in rows)
    out = dict(age=age, group=group, n=len(rows), still=total("still"), quick=total("quick"),
               long=sum(r["length"]>=10 for r in rows))
    for a in ("S_","J_"):
        for name in ("offered","changed","strict"):
            out[a+name] = total(a+name)
        for t in TIMES:
            out[a+t+"_earlier"] = sum(r[a+t]>0 for r in rows)
            out[a+t+"_later"] = sum(r[a+t]<0 for r in rows)
        out[a+"saved"] = total(a+"finish")
        out[a+"mean"] = round(total(a+"finish")/len(rows),4)
        if group in ("all","same","chain","selected"):
            layouts = defaultdict(lambda:[0,0])
            for r in rows:
                v = layouts[r["layout"]]
                v[0] += r[a+"finish"]
                v[1] += 1
            out[a+"lo"], out[a+"hi"] = interval(layouts,lambda s,n:s/n)
        else:
            out[a+"lo"], out[a+"hi"] = "", ""
    out["J_vs_S"] = round((total("J_finish")-total("S_finish"))/len(rows),4)
    out["diff_lo"], out["diff_hi"] = "", ""
    if group in ("all","selected","single","same","chain"):
        paired = defaultdict(lambda:[0,0])
        for r in rows:
            v = paired[r["layout"]]
            v[0] += r["J_finish"] - r["S_finish"]
            v[1] += 1
        out["diff_lo"], out["diff_hi"] = interval(paired,lambda s,n:s/n)
    both = sum(r["S_strict"] and r["J_strict"] for r in rows)
    out.update(both=both, only_S=total("S_strict")-both, only_J=total("J_strict")-both,
               neither=len(rows)-total("S_strict")-total("J_strict")+both,
               J_strict_no_S_plan=sum(r["J_strict"] and not r["S_offered"] for r in rows))
    return out


def main():
    rules = {r["age"]:r["mask"] for r in read(OUT/"rules.csv")}
    points = [compare(s, arms, rules[s["age"]]) for s, arms in audited_sites()]
    write(OUT/"paired.csv",points)
    results = []
    for age in AGES:
        data = [r for r in points if r["age"]==age]
        groups = {"all":data, "selected":[r for r in data if r["selected"]]}
        for state in STATES:
            groups[state] = [r for r in data if r["state"]==state]
        for flag in ("same","loop","linked_all","stationary"):
            groups[flag] = [r for r in data if r["mask"] & BITS[flag]]
        # 仅用于解释两种处理各自覆盖的情况。要到下一拍实际试过 BFS 才有这项信息。
        for name in ("same","single","selected"):
            for offered in (0,1):
                groups[f"{name}_S{offered}"] = [r for r in groups[name]
                                                if r["still"] and r["S_offered"]==offered]
        for name, rows in groups.items():
            if rows:
                results.append(summarize(age,name,rows))
    write(OUT/"actions.csv",results)
    print(len(points), "verified sites,",len({key(r)[:-1] for r in points}),"distinct segments")


if __name__ == "__main__":
    main()
