"""Summarize the paired protocol experiment using only Python's standard library."""
import csv
from collections import Counter, defaultdict
from pathlib import Path

folder = Path(__file__).resolve().parent
with (folder / "pairs.csv").open(newline="", encoding="utf-8") as source:
    rows = list(csv.DictReader(source))

groups = defaultdict(list)
seen = set()
for r in rows:
    key = (r["groups"], r["pct"], r["seed"], r["step"], r["droplet"])
    if key in seen:
        raise ValueError(f"duplicate injection: {key}")
    seen.add(key)
    groups[key[:3]].append(r)
groups[("all", "", "")] = rows

def time(row, mode, measure):
    return int(row[f"{mode}_{measure}"])

def delta(row, mode, measure):
    return time(row, mode, measure) - time(row, "base", measure)

with (folder / "summary.csv").open("w", newline="", encoding="utf-8") as output:
    writer = csv.writer(output)
    writer.writerow("groups pct seed policy injections complete arrival_later start_later "
                    "finish_later finish_equal finish_earlier min_finish_delta max_finish_delta "
                    "arrived_late_without_later_start started_late_without_later_finish "
                    "next_step_repeated retry_preferred faster_than_other slower_than_other".split())
    for key, cases in groups.items():
        for mode, other in (("retry", "replan"), ("replan", "retry")):
            done = [r for r in cases if time(r, mode, "finish") >= 0]
            both = [r for r in done if time(r, other, "finish") >= 0]
            differences = [delta(r, mode, "finish") for r in done]
            if any(not (0 < time(r, mode, "arrival") <= time(r, mode, "start")
                        <= time(r, mode, "finish")) for r in done):
                raise ValueError("invalid milestone order")
            writer.writerow([*key, mode, len(cases), len(done),
                             sum(delta(r, mode, "arrival") > 0 for r in done),
                             sum(delta(r, mode, "start") > 0 for r in done),
                             sum(d > 0 for d in differences), differences.count(0),
                             sum(d < 0 for d in differences), min(differences, default=""),
                             max(differences, default=""),
                             sum(delta(r, mode, "arrival") > 0 and delta(r, mode, "start") <= 0 for r in done),
                             sum(delta(r, mode, "start") > 0 and delta(r, mode, "finish") <= 0 for r in done),
                             sum(int(r[f"{mode}_same_move"]) for r in cases),
                             sum(int(r["retry_accepted"]) for r in cases) if mode == "retry" else "",
                             sum(time(r, mode, "finish") < time(r, other, "finish") for r in both),
                             sum(time(r, mode, "finish") > time(r, other, "finish") for r in both)])
for mode in ("retry", "replan"):
    print(mode, "finish differences", sorted(Counter(delta(r, mode, "finish") for r in rows
                                                    if time(r, mode, "finish") >= 0).items()))
paired = [r for r in rows if min(time(r, mode, "finish") for mode in ("replan", "retry")) >= 0]
saved = sum(max(0, time(r, "replan", "finish") - time(r, "retry", "finish")) for r in paired)
print(f"Best of these two decisions vs always replan: {saved} steps across {len(paired)} finished pairs")
