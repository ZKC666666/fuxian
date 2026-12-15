"""Check paired fault identities and aggregate routing time over calls, not trials."""
import csv
from pathlib import Path

ROOT = Path(__file__).resolve().parent
FIELDS = "groups pct seed droplet step from_x from_y to_x to_y".split()


def read(name):
    with (ROOT / name).open(encoding="utf-8", newline="") as source:
        return list(csv.DictReader(source))


def site(row):
    return tuple(row[key] for key in FIELDS)


def check(rows, reference):
    expected = {(k, m, g) for k in reference for m in ("replan", "retry") for g in ("0", "1")}
    for row in rows:
        key, mode, gate = site(row), row["mode"], row["owners"]
        expected.remove((key, mode, gate))
        baseline = reference[key]
        if baseline["base_finish"] != row["base_finish"]:
            raise ValueError(f"changed no-fault control: {key}")
        if gate == "0" and row["finish"] != baseline[mode + "_finish"]:
            raise ValueError(f"changed original outcome: {key}, {mode}")
    if expected:
        raise ValueError(f"missing comparisons: {len(expected)}")


def summarize(rows):
    def total(field):
        return sum(int(r[field]) for r in rows)

    done = [int(r["finish"]) for r in rows if int(r["finish"]) > 0]
    calls, searches = total("decisions"), total("searches")
    return [len(rows), len(done), sum(done), round(sum(done)/len(done), 4) if done else "",
            calls, round(total("total_ns")/calls/1000, 4), max(int(r["peak_ns"]) for r in rows)/1000,
            total("over250"), round(100*total("over250")/calls, 6), searches,
            total("failed_searches"), total("limit_hits"), total("search_over250"),
            round(total("search_ns")/searches/1000, 4) if searches else ""]


def main():
    reference = {site(r): r for r in read("pairs.csv")}
    if len(reference) != 4382:
        raise ValueError("unexpected site count")
    rows = read("owners.csv")
    check(rows, reference)
    focus = read("owners_focus.csv")
    check(focus, {k: r for k, r in reference.items() if r["replan_finish"] == r["retry_finish"] == "-1"})
    before = {(site(r), r["mode"]): r["finish"] for r in rows if r["owners"] == "0"}
    print("Changed finishes:", sum(r["finish"] != before[site(r), r["mode"]] for r in rows))
    with (ROOT / "owners_summary.csv").open("w", encoding="utf-8", newline="") as out:
        writer = csv.writer(out)
        writer.writerow("scope mode owners trials done sum_steps_done mean_steps_done decisions mean_us "
                        "peak_us over250 over_pct searches failed limit_hits search_over250 search_mean_us".split())
        for label, trials in (("all", rows), ("focus", focus)):
            for mode in ("replan", "retry", "both"):
                for flag in ("0", "1"):
                    group = [r for r in trials if r["owners"] == flag and mode in (r["mode"], "both")]
                    writer.writerow([label, mode, flag, *summarize(group)])


if __name__ == "__main__":
    main()
