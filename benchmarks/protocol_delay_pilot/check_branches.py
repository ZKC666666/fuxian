"""核查同一配对下单个分支改变的影响，单独报告人工干预。"""
from collections import defaultdict
from pathlib import Path
import sys

from check_impact import read, write
from check_site_replay import key
from check_wave import read_trials


def gain(block):
    a, b = (block[m]["finish"] for m in "AB")
    return a-b if min(a,b)>0 else None


def natural(root, runs):
    # 先在同一入口配对内比较，再把两种配对合回同一套物理布局。
    groups = defaultdict(list)
    layouts = defaultdict(list)
    for (layout,draw,level), block in sorted(runs.items()):
        value = gain(block)
        layouts[layout].append(value)
        if block["B"]["eligible"]:
            groups[layout,level].append(value)
    summary = []
    for layout, values in layouts.items():
        assert len(values) == 16
        ok = [v for v in values if v is not None]
        summary.append(dict(layout=layout, common=len(ok), saved=sum(ok),
                            wins=sum(v>0 for v in ok), losses=sum(v<0 for v in ok)))
    write(root/"by_layout.csv", summary)
    rows = []
    for (layout,level), values in groups.items():
        assert len(values) == 8
        ok = [v for v in values if v is not None]
        rows.append(dict(layout=layout,level=level,common=len(ok),
                         **{f"draw{i}":v for i,v in enumerate(values)},
                         both=int(bool(ok) and min(ok)<0<max(ok))))
    write(root/"by_pairing.csv",rows)


def terminal_rows(root, samples, runs):
    groups = defaultdict(lambda:defaultdict(dict))
    expected = {k for k,block in runs.items() if k[1]=="draw0" and block["B"]["eligible"]}
    for r in read(root/"branches.csv"):
        k = key(r)
        j, m = r["flip"], r["method"]
        assert k in expected and m in ("A","B") and m not in groups[k][j]
        n = samples[k]["n"]
        assert -1 <= j < n and (r["i"],r["j"]) == (runs[k]["B"]["i"],runs[k]["B"]["j"])
        original = list(samples[k]["outcomes"])
        if j >= 0:
            original[j] = "W" if original[j]=="O" else "O"
        else:
            assert r["finish"] == runs[k][m]["finish"]
        assert r["outcomes"] == "".join(original)
        for name in ("detect","issued","arrival","idle"):
            r[name] = list(map(int,r[name].split()))
            assert len(r[name]) == n
        if r["finish"] > 0:
            assert max(r["arrival"])+1 == r["finish"]
            for d,t,a,w in zip(r["detect"],r["issued"],r["arrival"],r["idle"]):
                assert t == d+1 and 0<d<t<=a and 0<=w<=a-t+1
        groups[k][j][m] = r
    assert set(groups) == expected
    for k, cases in groups.items():
        assert set(cases) == set(range(-1,samples[k]["n"]))
        for j, block in cases.items():
            assert set(block) == {"A","B"}
            if j>=0:
                for m in "AB":
                    assert block[m]["detect"][j] == cases[-1][m]["detect"][j]
    return groups


def last(r):
    if r["finish"]<0:
        return []
    return [idx for idx,t in enumerate(r["arrival"]) if t==max(r["arrival"])]


def flipped_rows(groups):
    for (layout,_,level), cases in sorted(groups.items()):
        base = cases[-1]
        for j, block in sorted(cases.items()):
            if j<0:
                continue
            old, new = gain(base), gain(block)
            changed = base["A"]["outcomes"][j] + block["A"]["outcomes"][j]
            row = dict(layout=layout,level=level,flip=j,change=changed,
                       involved=int(j in (base["A"]["i"],base["A"]["j"])),
                       common=int(None not in (old,new)),before=old,after=new,
                       reversal=int(None not in (old,new) and old*new<0),
                       ever_last=int(any(j in last(r) for arm in (base,block) for r in arm.values())))
            for m in "AB":
                for suffix, r in (("0",base[m]),("1",block[m])):
                    tag = m+suffix
                    row[tag] = r["finish"]
                    row[tag+"_last"] = " ".join(map(str,last(r)))
                    row[tag+"_arrival"] = r["arrival"][j]
            yield row


def report(root, groups):
    rows = list(flipped_rows(groups))
    write(root/"effects.csv",rows)
    summary = []
    for name, group in [("all",rows), ("swap",[r for r in rows if r["involved"]]),
                        ("other",[r for r in rows if not r["involved"]])]:
        common = [r for r in group if r["common"]]
        flips = [r for r in common if r["reversal"]]
        summary.append(dict(group=name, changes=len(group), common=len(common),
                            strict_base=sum(r["before"]!=0 for r in common),
                            reversed=len(flips), win_to_loss=sum(r["before"]>0 for r in flips),
                            loss_to_win=sum(r["before"]<0 for r in flips),
                            pairings=len({(r["layout"],r["level"]) for r in flips}),
                            layouts=len({r["layout"] for r in flips}),
                            flipped_is_last=sum(r["ever_last"] for r in flips)))
    write(root/"branch_summary.csv",summary)
    print(f"Checked {len(groups)} wirings, {len(rows)} one-outcome changes.")
    example = next((r for r in rows if r["reversal"]),None)
    if example:
        print("First reversal:", example["layout"], example["level"], example["flip"])
        if (root/"example_paths.csv").exists():
            check_example(root,example,groups)


def check_example(root, selected, groups):
    k = selected["layout"], "draw0", selected["level"]
    j = selected["flip"]
    history = defaultdict(list)
    routes = defaultdict(dict)
    for r in read(root/"example_paths.csv"):
        assert (r["layout"],r["level"]) == (k[0],k[2])
        history[r["method"],r["variant"]].append(r)
    for r in read(root/"example_routes.csv"):
        assert (r["layout"],r["level"]) == (k[0],k[2])
        by_id = routes[r["method"],r["variant"]]
        assert r["drop"] not in by_id
        by_id[r["drop"]] = r
    for m in "AB":
        reveal = groups[k][-1][m]["detect"][j]
        for v,flip in (("draw0",-1),(f"flip{j}",j)):
            data = groups[k][flip][m]
            n = len(data["outcomes"])
            pulses = history[m,v]
            assert len(pulses) == data["finish"]
            assert len(routes[m,v]) == 4*n
            moved, waited = defaultdict(int), defaultdict(int)
            for tick, r in enumerate(pulses,1):
                assert r["tick"] == tick
                if tick <= reveal:
                    ref = history[m,"draw0"][tick-1]
                    assert all(r[p]==ref[p] for p in ("positions","moves","starts","completions"))
                for cmd in r["moves"].split():
                    drop,x,y,u,w = map(int,cmd.split("/"))
                    assert abs(x-u)+abs(y-w)<=1
                    if (x,y)==(u,w):
                        waited[drop]+=1
                    else:
                        moved[drop]+=1
            for drop,r in routes[m,v].items():
                assert (moved[drop],waited[drop]) == (r["moved"],r["idle"])
                if drop>3*n:
                    idx = drop-3*n-1
                    assert r["arrival"] == data["arrival"][idx]
                    assert r["issued"] == data["issued"][idx]
    print("Example traces and terminal timings verified.")


if __name__ == "__main__":
    root = Path(sys.argv[1])
    samples, runs = read_trials(root)
    natural(root,runs)
    report(root,terminal_rows(root,samples,runs))
