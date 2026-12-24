"""核对物理入口集合、配对和抽样，保留与上一轮相同的样本规模。"""
from check_impact import read
from check_site_replay import ROOT, key, ports
from verify_slack import verify_slack


def verify(root):
    previous = verify_slack(ROOT/"slack_results")
    assert previous == {key(r):r for r in read(root/"slack/inputs.csv")}
    fresh = verify_slack(root, "wait")
    prior_sites = {frozenset(ports(r).values()) for r in previous.values()}
    for r in read(root/"wait/inputs.csv"):
        assert frozenset(ports(r).values()) not in prior_sites
        assert fresh[key(r)] == r
    return previous, fresh


if __name__ == "__main__":
    verify(ROOT/"wait_results")
