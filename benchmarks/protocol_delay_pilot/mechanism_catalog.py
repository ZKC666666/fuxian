"""将 93 个现场按是否全胜分别列出，并核对报告中的两段间距证据。"""
from check_impact import read, write
from mechanism_rule import OUT, key
from mechanism_paths import paths, Route
from trace_effects import near


def index():
    sites = [r for r in read(OUT/"sites.csv") if r["category"] == "benefit"]
    wins = {key(r): r["win"] for r in read(OUT.parent/"stability_results/categories.csv")}
    lines = ["# 93 个稳定收益现场逐项索引", "",
             "每行对应 128 次分支。第三方提前指排除争路双方所属任务后，其他工位两滴到齐时间合计提前的次数。"
             "末位提前指原本最后到出口的任务输入更早到齐。间距链只统计能逐步追到原末位任务较晚输入滴的次数。"
             "争路顺序用原先行滴 → 换序先行滴表示。", ""]
    all_cases = list(read(OUT/"decomposition.csv"))
    for perfect, title in ((1, "全胜 29 个"), (0, "其余稳定收益 64 个")):
        lines.extend(["## "+title, "", "|布局|配对|现场序号|控制步|争路顺序|更快|平均省步|第三方提前|末位提前|间距链|",
                      "|---|---|---:|---:|---|---:|---:|---:|---:|---:|"])
        for r in sites:
            if perfect != r["perfect"]:
                continue
            total = sum(x["third_total"] > 0 for x in all_cases if key(x) == key(r))
            lines.append(f'|{r["layout"]}|{r["level"]}|{r["index"]}|{r["tick"]}|{r["a"]} → {r["b"]}|'
                         f'{wins[key(r)]}|{float(r["gain"]):.2f}|{total}|{r["ready_earlier"]}|{r["chains"]}|')
        lines.append("")
    (OUT/"catalog.md").write_text("\n".join(lines), encoding="utf-8")
    flags = {key(x): x for x in read(OUT/"look_signals.csv") if x["h"] == 8}
    sample = [x for x in all_cases if x["draw"] % 16 == 0]
    rows = []
    for f in ("third_total", "third_peak", "early_wait", "predicted"):
        selected = [x for x in sample if (flags[key(x)]["third"] if f == "predicted" else x[f]) > 0]
        rows.append(dict(field=f, matches=len(selected), faster=sum(x["gain"] > 0 for x in selected),
                         slower=sum(x["gain"] < 0 for x in selected),
                         actual=sum(x["third_total"] > 0 for x in selected),
                         mean=round(sum(x["gain"] for x in selected)/len(selected), 5)))
    write(OUT/"signals_vs_outcomes.csv", rows)


def example():
    runs = {}
    for r in paths(0):
        if (r["layout"], r["level"], r["variant"]) == ("new15_30009", "random", "0") and r["index"] in ("0","13"):
            runs[r["method"]] = {i: Route.decode(s) for i,s in enumerate(r["routes"].split(), 1)}
    rows = []
    for tick, parent, child in ((33, 30, 23), (39, 23, 27)):
        r, s = runs["R"], runs["S"]
        assert r[child].point(tick-1) == s[child].point(tick-1)
        dest = s[child].point(tick)
        assert near(r[parent].point(tick-1), dest) < 2 <= near(s[parent].point(tick-1), dest)
    for d in (21,30,23,27,28,44,59):
        for method, run in runs.items():
            x = run[d]
            row = dict(method=method, droplet=d, issued=x.issued, arrival=x.arrival, wait=x.path.count("."))
            for t in (19,20,32,33,38,39):
                row[f"t{t}"] = "/".join(map(str,x.point(t))) if x.issued <= t <= x.arrival else ""
            rows.append(row)
    write(OUT/"example.csv", rows)


if __name__ == "__main__":
    index()
    example()
