"""只提取发生冲突时的已知信息。排除实际到达、抽样结果和完工时间。"""
from check_impact import read
from conflict_features import features, point
from freeze_stability import OUT, OLD


def event_key(row):
    return row["layout"], row["level"], row["index"]


def indicators(e, current, n, scores):
    ctx = features(e, n, current)
    a, b = e["dist_a"], e["dist_b"]
    pa, pb = e["peer_a"], e["peer_b"]
    delta = ctx["covered_R"] - ctx["covered_S"]
    wait_a = e["from_a"] == e["alt_a"]
    wait_b = e["from_b"] == e["base_b"]

    def paired_cost(method):
        total = 0
        for label, peer in (("a", pa), ("b", pb)):
            target = current[e[label]][1]
            dest = point(e[f"{method}_{label}"])
            distance = sum(abs(p-q) for p, q in zip(target, dest))
            total += max(distance, peer)
        return total

    same_job = (e["a"]-1)//2 == (e["b"]-1)//2
    flags = dict(early=e["tick"] <= 10, late=e["tick"] >= 16, same_job=same_job,
                 a_waits=wait_a, b_waits=wait_b, a_moves=not wait_a, b_moves=not wait_b,
                 b_farther=b > a, a_farther=a > b, b_near=b <= 8, a_near=a <= 8,
                 b_late=b > pb, a_late=a > pa, a_slack=a+2 <= pa, b_slack=b+2 <= pb,
                 b_longer_job=max(b, pb) > max(a, pa),
                 paired_gain=not same_job and paired_cost("alt") < paired_cost("base"),
                 dense=ctx["neighbors"] >= 2, sparse=ctx["neighbors"] == 0,
                 opens=delta > 0, closes=delta < 0)
    for h in (1, 2, 4, 8, 16):
        original, alternate = scores[h]
        flags[f"swap{h}"] = alternate < original
        flags[f"keep{h}"] = original < alternate
    return {f: int(x) for f, x in flags.items()}


def collect(wires):
    allowed = "tick a b dist_a peer_a dist_b peer_b from_a from_b base_a base_b alt_a alt_b".split()
    events = {event_key(r): {f: r[f] for f in allowed}
              for r in read(OLD/"look/events.csv") if r["variant"] == "draw0"}
    previews = {}
    for r in read(OLD/"predictions.csv"):
        if r["variant"] == "draw0":
            previews.setdefault(event_key(r), {})[r["h"]] = (
                (r["rmax"], r["rsum"]), (r["smax"], r["ssum"]))
    observed = {}
    for row in read(OUT/"scenes.csv"):
        k = event_key(row)
        assert k not in observed
        n, _, group, _ = wires[k[:2]]
        e = events[k]
        assert group[k[2]-1] == (k[2], e["tick"], e["a"], e["b"])
        current = {}
        for raw in row["positions"].split():
            d, x, y, gx, gy = map(int, raw.split("/"))
            assert d not in current
            current[d] = ((x, y), (gx, gy))
        observed[k] = indicators(e, current, n, previews[k])
    assert len(observed) == 666
    return observed
