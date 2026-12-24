"""核对首轮工位互换及四组完整仿真，按物理布局配对汇总。"""
from argparse import ArgumentParser
from collections import defaultdict
from math import ceil
from pathlib import Path
from statistics import mean

from check_impact import read, write
from check_site_replay import key
from summarize_preview import interval, mean_us, over

GROUPS = ("normal", "stress", "dense")
METHODS = "ABCD"
COMPARISONS = ("AB", "AC", "AD", "CD", "BD")
PARTS = ("field", "wait", "pibt", "bfs")
DRAWS = {f"draw{i}" for i in range(4)}
LIMIT = 500
BUDGET_NS = 250_000


def require(valid: bool, where: object, reason: str) -> None:
    if not valid:
        raise ValueError(f"{where} {reason}")


def inputs(folder: Path) -> dict:
    samples = {}
    draws = defaultdict(set)
    wiring = {}
    for r in read(folder / "inputs.csv"):
        k = key(r)
        layout, variant, level = k
        require(k not in samples, k, "输入重复")
        require(len(r["outcomes"]) == r["n"], k, "分支结果个数错误")
        # 独立抽样的结果允许相同，核对编号和物理配置即可。
        pair = layout, level
        draws[pair].add(variant)
        config = r["n"], r["ports"]
        require(wiring.setdefault(pair, config) == config, k, "同一配置的入口或规模变化")
        samples[k] = r["n"]
    require(bool(samples), folder, "输入为空")
    for pair, variants in draws.items():
        require(variants == DRAWS, pair, "应有 draw0 至 draw3 四份抽样")
    return samples


def check_plan(r: dict, n: int) -> tuple:
    tag = (*key(r), r["method"])
    i, j = r["i"], r["j"]
    for name in ("base", "swap", "chosen"):
        r[name] = tuple(map(int, r[name].split()))
    base = r["base"]
    require(len(base) == n and len(set(base)) == n and min(base) > 0, tag, "原始工位缺少或重复")
    require(r["eligible"] in (0, 1) and r["accept"] in (0, 1), tag, "标志字段错误")
    expected = list(base)
    if r["eligible"]:
        require(0 <= i < n and 0 <= j < n and i != j, tag, "候选下标错误")
        expected[i], expected[j] = expected[j], expected[i]
    else:
        require((i, j) == (-1, -1), tag, "无交换时下标必须均为 -1")
    require(r["swap"] == tuple(expected), tag, "候选没有按指定的两项互换")
    require(r["accept"] <= r["eligible"], tag, "接受了不存在的候选")
    if r["method"] in "AB":
        require(r["accept"] == (r["method"] == "B" and r["eligible"]), tag, "A/B 的接受规则不符")
    chosen = r["swap"] if r["accept"] else base
    require(r["chosen"] == chosen, tag, "最终工位与接受标志不符")
    return base, r["swap"], i, j, r["eligible"]


def check_time(r: dict) -> None:
    tag = (*key(r), r["method"])
    finish = r["finish"]
    require(finish == -1 or 3 <= finish <= LIMIT, tag, "结束步不合法")
    steps = finish if finish > 0 else LIMIT
    cycles = list(map(int, r["cycles_ns"].split()))
    placement = list(map(int, r["placement_ns"].split()))
    require(len(cycles) == len(placement) == steps, tag, "逐步时间记录数不符")
    require(all(0 <= p <= c for p, c in zip(placement, cycles)), tag, "选址计时超出控制步")
    require(0 <= r["plan_ns"] <= placement[2], tag, "判定未计入第 3 步选址")
    parts = [r[name + "_ns"] for name in PARTS]
    require(min(parts) >= 0 and sum(parts) + sum(placement) <= sum(cycles), tag, "分项计时重叠或错误")
    r["cycles_ns"] = cycles
    r["placement_ns"] = sum(placement)


def load_batch(folder: Path) -> dict:
    sizes = inputs(folder)
    runs = defaultdict(dict)
    plans, decisions = {}, {}
    for r in read(folder / "runs.csv"):
        k = key(r)
        m = r["method"]
        require(k in sizes and m in set(METHODS) and m not in runs[k], (k, m), "未知或重复运行")
        pair = k[0], k[2]
        plan = check_plan(r, sizes[k])
        require(plans.setdefault(pair, plan) == plan, (k, m), "同一配置的组间或抽样间候选不一致")
        require(decisions.setdefault((pair, m), r["accept"]) == r["accept"], (k, m), "判定随未来分支改变")
        check_time(r)
        runs[k][m] = r
    for k in sizes:
        row = runs[k]
        require(set(row) == set(METHODS), k, "未完成四组对照")
        for m, r in row.items():
            ref = row["B" if r["accept"] else "A"]
            require(r["finish"] == ref["finish"], (k, m), "同一选址的完工结果不一致")
    return dict(runs)


def online(rows: list) -> dict:
    finished = sorted(r["finish"] for r in rows if r["finish"] > 0)
    tail = ceil(len(finished) / 10)
    return dict(cases=len(rows), done=len(finished), done_pct=round(100 * len(finished) / len(rows), 4),
                total=sum(finished), p90=finished[ceil(0.9 * len(finished)) - 1] if finished else "",
                worst10_mean=round(mean(finished[-tail:]), 3) if tail else "",
                eligible=sum(r["eligible"] for r in rows), accepted=sum(r["accept"] for r in rows))


def timing(rows: list) -> dict:
    cycles = sorted(t for r in rows for t in r["cycles_ns"])
    step3 = [r["cycles_ns"][2] for r in rows]
    total = sum(cycles)
    # 选址内包含判定与试走。独立列出判定均值，不能再加到总耗时中。
    parts = {name: sum(r[name + "_ns"] for r in rows) for name in ("placement", *PARTS)}
    parts["other"] = total - sum(parts.values())
    pct = {name + "_pct": round(100 * ns / total, 4) if total else "" for name, ns in parts.items()}
    return dict(steps=len(cycles), total_ms=round(total / 1e6, 3), mean_us=mean_us(cycles),
                p99_us=cycles[ceil(len(cycles) * 0.99) - 1] / 1000, over=over(cycles),
                step3_us=mean_us(step3), step3_over=over(step3),
                plan_us=mean_us([r["plan_ns"] for r in rows]), **pct)


def wins(pairs: list) -> dict:
    return dict(faster=sum(x > y > 0 for _, x, y in pairs), same=sum(x == y > 0 for _, x, y in pairs),
                slower=sum(0 < x < y for _, x, y in pairs), rescued=sum(x < 0 < y for _, x, y in pairs),
                lost=sum(y < 0 < x for _, x, y in pairs), both_timeout=sum(x == y == -1 for _, x, y in pairs))


def compare(pairs: list, group: str) -> dict:
    common = [(k, a, b) for k, a, b in pairs if min(a, b) > 0]
    base = sum(a for _, a, _ in common)
    saved = sum(a - b for _, a, b in common)
    # 汇总时同一规模的常规、对边、高负载布局仍分别重抽，维持场景占比。
    if group == "all":
        common = [((f"{k[0]}/{k[1]}", *k[2:]), a, b) for k, a, b in common]
    lo, hi = interval(common) if common else ("", "")
    return dict(common=len(common), base=base, saved=saved,
                pct=round(100 * saved / base, 4) if base else "", lo=lo, hi=hi, **wins(pairs))


def fallback(data: dict, method: str) -> dict:
    """仅回看判定本身超预算时退回 A 的结果，不推算提前中断的实际延迟。"""
    pairs = []
    rejected = accepted = 0
    for k, row in data.items():
        base, trial = row["A"], row[method]
        expired = trial["plan_ns"] > BUDGET_NS
        rejected += expired
        choice = base if expired else trial
        accepted += choice["accept"]
        pairs.append((k, base["finish"], choice["finish"]))
    finished = [b for _, _, b in pairs if b > 0]
    return dict(reverted=rejected, kept_swaps=accepted, done=len(finished), total=sum(finished),
                saved=sum(a - b for _, a, b in pairs if min(a, b) > 0), **wins(pairs))


def summarize(folder: Path, group: str, data: dict) -> None:
    policies, clocks, paired, gate = [], [], [], []
    for method in METHODS:
        rows = [row[method] for row in data.values()]
        policies.append(dict(group=group, method=method, **online(rows)))
        clocks.append(dict(group=group, method=method, **timing(rows)))
        if method == "A":
            continue
        # 只看可交换的样本。无论该组接受还是拒绝，一律以换位 B 相对原位 A 的实测结果分档。
        for accept in (1, 0):
            subset = [(k, row["A"]["finish"], row["B"]["finish"]) for k, row in data.items()
                      if row[method]["eligible"] and row[method]["accept"] == accept]
            gate.append(dict(group=group, method=method, accept=accept, cases=len(subset), **wins(subset)))
    for ref, test in COMPARISONS:
        pairs = [(k, row[ref]["finish"], row[test]["finish"]) for k, row in data.items()]
        paired.append(dict(group=group, ref=ref, test=test, **compare(pairs, group)))
    budget = [dict(group=group, method=m, **fallback(data, m)) for m in METHODS]
    for name, table in (("online", policies), ("timing", clocks), ("paired", paired),
                        ("gate", gate), ("budget", budget)):
        write(folder / (name + ".csv"), table)
    print(group, len(data), "cases, four methods verified")


def main() -> None:
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("group", nargs="?", choices=GROUPS, help="单独分析一个场景，不写总表")
    args = parser.parse_args()
    combined = {}
    for group in ([args.group] if args.group else GROUPS):
        folder = args.root / group
        runs = load_batch(folder)
        summarize(folder, group, runs)
        combined.update({(group, *k): row for k, row in runs.items()})
    if not args.group:
        summarize(args.root, "all", combined)


if __name__ == "__main__":
    main()
