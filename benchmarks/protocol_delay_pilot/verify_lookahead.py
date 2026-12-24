"""检查预演组几何、分支与输入配对。"""
from check_impact import read
from check_site_replay import ROOT, key, ports
from verify_propagation import verify
from verify_slack import verify_slack

FOLDER=ROOT/"lookahead_results"


def check():
    earlier=verify()
    known={frozenset(ports(r).values()) for batch in earlier.values() for r in batch.values()}
    for p in ("slack_results/slack","wait_results/wait"):
        known.update(frozenset(ports(r).values()) for r in read(ROOT/p/"inputs.csv"))
    assert len(known)==160
    fresh=verify_slack(FOLDER,"look")
    for k,r in fresh.items():
        assert frozenset(ports(r).values()) not in known
        assert 30000<=int(k[0].split("_")[1])<30016
        assert k[1] in ("draw0","draw1","draw2","draw3") and k[2] in ("reverse","random")
    print("32 new geometries checked against 1120 earlier geometries")
    return fresh


if __name__=="__main__":
    check()
