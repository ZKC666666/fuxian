"""仅从已完成的等待拍中提取信号。未来长度只在标注与评估环节使用。"""
from collections import defaultdict
from random import Random
from wait_cohort import ROOT, runs, segments, diagnostic, get_code, write

OUT = ROOT/"onset_results"
FIELDS = ("vacating", "history", "stationary", "linked", "loop", "multiple", "fixed",
          "same", "tight", "none", "opening", "closing", "linked_all",
          "growing", "switched", "opposed", "search_failed")
BITS = {name: 1 << j for j, name in enumerate(FIELDS)}


def frame(rows, drop, tick):
    why, legal, flags, search, blocker = diagnostic(get_code(rows, drop, tick))
    direct = why == 2
    fixed = direct and bool(flags & 3)
    single = direct and not fixed and blocker > 0
    chain = [drop]
    while get_code(rows, chain[-1], tick) < 0:
        reason, _, state, _, other = diagnostic(get_code(rows, chain[-1], tick))
        if reason != 2 or state & 3 or other <= 0:
            break
        chain.append(other)
        if other in chain[:-1]:
            break
    return dict(vacating=single and get_code(rows, blocker, tick) >= 0,
                history=why == 3, stationary=single and get_code(rows, blocker, tick) < 0,
                linked=len(chain)>=3, loop=chain[-1] in chain[:-1],
                multiple=direct and blocker == -1 and not fixed, fixed=fixed,
                tight=legal <= 1, none=legal == 0, opposed=direct and bool(flags & 8),
                search_failed=search == -1, peer=blocker if single else 0,
                legal=legal, depth=len(chain)-1)


def feature(prefix):
    last = prefix[-1]
    peers = {p["peer"] for p in prefix if p["peer"]}
    flags = dict(last)
    flags.update(same=len(prefix)>1 and len(peers)==1 and all(p["stationary"] for p in prefix),
                 switched=len(peers)>=2, linked_all=len(prefix)>1 and all(p["linked"] for p in prefix),
                 opening=last["legal"]>prefix[0]["legal"], closing=last["legal"]<prefix[0]["legal"],
                 growing=last["depth"]>prefix[0]["depth"])
    state = ("clear" if last["vacating"] or last["history"] else
             "chain" if last["linked"] else "single" if last["stationary"] else
             "mixed" if last["multiple"] else "fixed" if last["fixed"] else "other")
    return state, sum(bit for name, bit in BITS.items() if flags[name])


def observations(group):
    for key, finish, n, rows in runs(group):
        for d, (issued, _, codes) in rows.items():
            for i, length in segments(codes):
                prefix = []
                for age in range(1, min(length, 4)+1):
                    start = issued+i
                    prefix.append(frame(rows, d, start+age-1))
                    state, mask = feature(prefix)
                    yield (*key, d, start, age, state, mask), length, finish


def sample():
    # 每组内独立等概率抽样，随机流不读取下一步动作或未来长度。
    pools = defaultdict(list)
    for x, _, _ in observations("unseen26"):
        if x[2] in (0, 16):
            pools[(*x[:3],x[5],x[6])].append(x)
    rng = Random(280509)
    lines = []
    records = []
    for k in sorted(pools):
        x = rng.choice(pools[k])
        lines.append(" ".join(map(str, x)))
        records.append(dict(zip(("layout","level","draw","id","start","age","state","mask"),x),
                            candidates=len(pools[k])))
    OUT.mkdir(exist_ok=True)
    text = "\n".join(lines)+"\n"
    locked = OUT/"sample.txt"
    if locked.exists():
        assert locked.read_text() == text
    else:
        locked.write_text(text, encoding="ascii")
    write(OUT/"sample.csv", records)
    print("sampled",len(records),"of",sum(map(len,pools.values())))


if __name__ == "__main__":
    sample()
