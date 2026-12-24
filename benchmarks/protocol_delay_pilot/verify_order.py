"""在读取回放结果之前独立核对布局、入口配对和抽样清单。"""
from check_impact import read
from check_site_replay import ROOT, key, ports
from verify_swap import verify

FOLDER = ROOT / "order_results"


def verify_order():
    previous = verify(ROOT/"swap_results")
    for group, folder in (("replica","wave"),("trace","trace"),("slack","slack"),("wait","wait")):
        for r in read(ROOT/(folder+"_results")/group/"inputs.csv"):
            assert previous.setdefault(frozenset(ports(r).values()),r["layout"]) == r["layout"]
    assert len(previous) == 1024
    cases,layouts,wires,draws = {},{},{},{}
    for r in read(FOLDER/"order"/"inputs.csv"):
        k = key(r)
        layout,draw,level = k
        assert r["n"] in (15,16) and layout.startswith(f"new{r['n']}_")
        assert 24000 <= int(layout.split("_")[1]) < 24032
        assert draw in {"draw0","draw1","draw2","draw3"} and level in {"reverse","random"}
        cells = frozenset(ports(r).values())
        assert len(cells)==2*r["n"] and cells not in previous
        assert layouts.setdefault(layout,cells)==cells
        assert wires.setdefault((layout,level),r["ports"])==r["ports"]
        assert draws.setdefault((layout,draw),r["outcomes"])==r["outcomes"]
        assert len(r["outcomes"])==r["n"] and set(r["outcomes"])<=set("OW")
        assert k not in cases
        cases[k] = r
    assert len(set(layouts.values()))==len(layouts)==64 and len(cases)==512
    assert len(set(wires.values()))==len(wires)==128 and len(draws)==256
    print("64 new layouts, 128 pairings, 512 inputs checked against 1024 earlier layouts")
    return cases


if __name__=="__main__":
    verify_order()
