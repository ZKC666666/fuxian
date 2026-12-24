"""只按入口位置集合去重，运行前固定新布局。"""
from pathlib import Path
import sys
from check_impact import read
from check_site_replay import ROOT, key, ports
from verify_swap import verify


def verify_inputs(root):
    history = verify(ROOT/"swap_results")
    for r in read(ROOT/"wave_results"/"replica"/"inputs.csv"):
        assert history.setdefault(frozenset(ports(r).values()), r["layout"]) == r["layout"]
    assert len(history) == 896
    samples, wiring, outcomes, cells = {}, {}, {}, {}
    for r in read(root/"trace"/"inputs.csv"):
        k = key(r)
        name, draw, level = k
        p = frozenset(ports(r).values())
        assert k not in samples and len(p) == 2*r["n"]
        assert set(r["outcomes"]) <= set("OW") and len(r["outcomes"]) == r["n"]
        assert history.setdefault(p,name)==name, (name,history[p])
        assert cells.setdefault(name,p)==p
        assert wiring.setdefault((name,level),r["ports"])==r["ports"]
        assert outcomes.setdefault((name,draw),r["outcomes"])==r["outcomes"]
        samples[k] = r
    assert len(cells)==64 and len(history)==960
    assert len(wiring)==len(set(wiring.values()))==128 and len(outcomes)==256
    assert len(samples)==512
    print("64 unseen layouts and 512 inputs checked.")
    return samples


if __name__=="__main__":
    verify_inputs(Path(sys.argv[1]))
