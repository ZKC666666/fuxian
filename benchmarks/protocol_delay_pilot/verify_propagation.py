"""核对回放样本和独立布局。"""
from check_site_replay import ROOT, ports, key
from check_impact import read
from verify_order import verify_order

ROOT_DIR = ROOT/"propagation_results"


def verify():
    old = verify_order()
    assert old == {key(r):r for r in read(ROOT_DIR/"order"/"inputs.csv")}
    from verify_slack import verify_slack
    new = verify_slack(ROOT_DIR,"screen")
    history = {frozenset(ports(r).values()) for r in old.values()}
    for path in ("slack_results/slack","wait_results/wait"):
        history.update(frozenset(ports(r).values()) for r in read(ROOT/path/"inputs.csv"))
    assert len(history)==128
    for k,r in new.items():
        assert frozenset(ports(r).values()) not in history
        assert k[1] in ("draw0","draw1","draw2","draw3") and k[2] in ("random","reverse")
        assert 27000<=int(k[0].split("_")[1])<27016
    print("32 additional layouts checked against 1088 earlier layouts")
    return {"order":old,"screen":new}


if __name__=="__main__":
    verify()
