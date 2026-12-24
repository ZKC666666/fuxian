"""仅根据入口、任务数、分支清单核对测试集。"""
from collections import Counter
from pathlib import Path
import sys
from check_site_replay import ROOT, ports, key
from check_impact import read
from verify_swap import verify


def verify_slack(root, group_name="slack"):
    old=verify(ROOT/"swap_results")
    for group,folder in (("replica","wave_results"),("trace","trace_results")):
        for r in read(ROOT/folder/group/"inputs.csv"):
            assert old.setdefault(frozenset(ports(r).values()),r["layout"])==r["layout"]
    assert len(old)==960
    samples,sites,pairs,draws={},{},{},{}
    for r in read(root/group_name/"inputs.csv"):
        k=key(r)
        layout,variant,level=k
        p=frozenset(ports(r).values())
        assert len(p)==2*r["n"] and old.setdefault(p,layout)==layout, (layout,old.get(p))
        assert sites.setdefault(layout,p)==p
        assert pairs.setdefault((layout,level),r["ports"])==r["ports"]
        assert draws.setdefault((layout,variant),r["outcomes"])==r["outcomes"]
        assert len(r["outcomes"])==r["n"] and set(r["outcomes"])<=set("OW")
        assert k not in samples
        samples[k]=r
    assert len(sites)==32 and Counter(map(len,sites.values()))=={30:16,32:16}
    assert len(samples)==256 and len(set(pairs.values()))==len(pairs)==64 and len(draws)==128
    print("32 new layouts, 64 pairings, 256 matched samples")
    return samples


if __name__=="__main__":
    verify_slack(Path(sys.argv[1]))
