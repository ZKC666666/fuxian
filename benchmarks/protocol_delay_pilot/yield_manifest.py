"""冻结上一阶段的配对极端样本。下标从零开始，与原输入表同序。"""
from collections import defaultdict, Counter
from adaptive_inputs import ROOT, OUT
from adaptive_stats import verified, key
from check_impact import read, write

DEST = ROOT / "yield_trace_results"


def select():
    cases = verified()
    missed = defaultdict(set)
    for r in read(OUT / "inspect.csv"):
        if r["arm"] == "E" and r["busy"] and r["eligible"] == "J" and r["planned_wait"]:
            missed[key(r)].add(r["tick"])
    result = []
    for i, row in enumerate(read(OUT / "inputs.csv")):
        arms = cases[key(row)]
        a, c, e = (arms[x]["finish"] for x in "ACE")
        assert c
        cohort = "fast" if a-c >= 10 else "slow" if a and c-a >= 10 else "other"
        if cohort == "other" and e:
            continue
        ticks = missed[key(row)]
        assert e or len(ticks) == 1
        result.append(dict(site=i, layout=row["layout"], variant=row["variant"], level=row["level"],
                           n=row["n"], cohort=cohort, A=a, C=c, E=e, missed=0 if e else min(ticks)))
    counts = Counter(r["cohort"] for r in result)
    assert (counts["fast"], counts["slow"], sum(not r["E"] for r in result)) == (183,118,18)
    return result


if __name__ == "__main__":
    rows = select()
    DEST.mkdir(exist_ok=True)
    write(DEST/"sites.csv", rows)
    with (DEST/"sites.txt").open("w", encoding="ascii") as f:
        for r in rows:
            print(r["site"], int(r["cohort"] != "other"), r["missed"], file=f)
    print(len(rows), Counter(r["cohort"] for r in rows))
