"""从固定输入、逐步轨迹和运行日志复核 Table III 变长流程。"""

import csv
import json
import re
import sys
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT.with_name("table_iii_v1_27")))
from audit_results import audit_positions, require


PAPER = {
    "n2c1m1_short": ("49.20", "99"),
    "n2c1m1_long": ("99.20", "150"),
    "n3c1m1_short": ("64.20", "129"),
    "n3c1m1_long": ("74.20", "213"),
    "n1c1m2_short": ("55.60", "Fail"),
    "n1c1m2_long": ("73.40", "Fail"),
}


def read_input(case):
    fields = {}
    for line in (ROOT / "inputs" / f"{case}.txt").read_text().splitlines():
        key, *values = line.split()
        require(key not in fields, f"duplicate input field: {key}")
        fields[key] = values[0] if key == "outcomes" else tuple(map(int, values))
    samples, controls, conditions = (fields[name][0] for name in ("samples", "controls", "conditions"))
    require(len(fields["outcomes"]) == (samples + controls) * conditions, "wrong trial site count")
    require(fields["outcomes"].count("F") == int(case.endswith("_long")), "wrong trial outcome pattern")
    return fields


def audit_cpp(trace, log, inputs):
    frames = [{}]
    starts, finishes = {}, {}
    outcomes = inputs["outcomes"]
    for line in trace.splitlines():
        if not line.startswith("step="):
            continue
        position_line, started, completed = line.split(" | ")
        step = len(frames)
        require(position_line.startswith(f"step={step} positions:"), "nonconsecutive C++ trace steps")
        positions = {int(key): (int(x), int(y), 1, 1) for key, x, y in
                     re.findall(r"d(\d+)@\((\d+),(\d+)\)", position_line)}
        audit_positions(positions, frames[-1], inputs["board"][0])
        frames.append(positions)
        for table, records in ((starts, started), (finishes, completed)):
            for operation in records.split()[1:]:
                require(operation not in table, f"duplicate C++ operation event: {operation}")
                table[operation] = step

    last_accept = 0
    first_mix = starts["merge/mix_0"]
    for site, outcome in enumerate(outcomes):
        check = f"start/check_{site}"
        require(finishes[check] - starts[check] == inputs["detect_cycles"][0], "wrong first check duration")
        accepted = finishes[check]
        if outcome == "F":
            check_droplets = frames[accepted].keys() - frames[accepted - 1].keys()
            waste_steps = [finishes[f"discard/waste_{side}"] for side in "ab"]
            for step in waste_steps:
                removed = frames[step - 1].keys() - frames[step].keys()
                require(step > accepted and len(removed) == 1 and removed <= check_droplets
                        and frames[step - 1][next(iter(removed))][:2] == inputs["waste"],
                        "C++ removed the wrong droplet or missed the Waste port")
            for side in "ab":
                prefix = f"retry_{site}/dispense_{side}_{site}"
                step = finishes[prefix]
                born = frames[step].keys() - frames[step - 1].keys()
                require(starts[prefix] > max(waste_steps)
                        and (*inputs[f"dispense_{side}_{site}"], 1, 1) in (frames[step][key] for key in born),
                        "C++ refilled before disposal or used the wrong inlet")
            check = f"retry_{site}/check_{site}"
            require(starts[check] > max(finishes[f"retry_{site}/dispense_{side}_{site}"] for side in "ab")
                    and finishes[check] - starts[check] == inputs["detect_cycles"][0], "C++ retry timing mismatch")
            accepted = finishes[check]
        last_accept = max(last_accept, accepted)
        mix = f"merge/mix_{site}"
        require(starts[mix] == first_mix and finishes[mix] - first_mix == inputs["mix_cycles"][0],
                "C++ final Mix timing mismatch")
    steps = len(frames) - 1
    require(last_accept < first_mix and steps == first_mix + inputs["mix_cycles"][0]
            and len(frames[-1]) == len(outcomes), "C++ final products incomplete")
    require(f"result=complete steps={steps} last_accept={last_accept} mix_start={first_mix} mixed={len(outcomes)}"
            in trace and log.splitlines() == ["exit_code=0", f"Table III C++ variable-length complete, steps={steps}"],
            "C++ result differs from its trace")
    return "complete", steps, last_accept, first_mix, ""


def audit_puddle(trace, log, inputs):
    outcomes = inputs["outcomes"]
    events, execution = trace["events"], trace["frames"]
    frames = [{}]
    commands = defaultdict(list)
    rejected, accepted, discarded = {}, {}, {}
    expected_inputs = {4 * site + offset: inputs[f"dispense_{side}_{site}"]
                       for site in range(len(outcomes)) for offset, side in enumerate("ab")}
    if "F" in outcomes:
        fail_site = outcomes.index("F")
        expected_inputs.update({4 * len(outcomes) + offset: inputs[f"dispense_{side}_{fail_site}"]
                                for offset, side in enumerate("ab")})
    input_steps, removals = {}, {}
    for step, frame in enumerate(execution, 1):
        positions = {item["id"]["id"]: (item["location"]["x"], item["location"]["y"],
                                       item["dimensions"]["x"], item["dimensions"]["y"])
                     for item in frame["droplets"]}
        audit_positions(positions, frames[-1], inputs["board"][0])
        frames.append(positions)
        for module in frame["modules"]:
            name, location = module["name"], module["location"]
            point = location["x"], location["y"]
            commands[name].append(step)
            if match := re.fullmatch(r"input -> (\d+)", name):
                key = int(match[1])
                require(key not in input_steps and key not in frames[step - 1]
                        and point == expected_inputs[key] and positions[key][:2] == point, "Puddle input mismatch")
                input_steps[key] = step
            if match := re.fullmatch(r"output\((\d+)\)", name):
                key = int(match[1])
                require(key not in removals and point == inputs["waste"] and frames[step - 1][key][:2] == point
                        and key not in positions, "Puddle removed the wrong droplet or missed the Waste port")
                removals[key] = step

    products = []
    last_accept = first_mix = 0
    for event in events:
        name, step = event["event"], event["step"]
        site = event.get("site")
        if name == "check":
            attempt, result = event["attempt"], event["result"]
            first_id = 4 * (site - 1 if attempt == 1 else len(outcomes))
            ids = [item["id"] for item in event["droplets"]]
            check = f"pair_check(site={site},attempt={attempt},result={result})"
            interval = list(range(step - inputs["detect_cycles"][0] + 1, step + 1))
            require(ids == [first_id + 2, first_id + 3] and all(key in frames[step] for key in ids)
                    and commands[check] == interval and max(input_steps[first_id], input_steps[first_id + 1]) < interval[0],
                    "Puddle check does not match executed commands")
            if attempt == 1:
                require(result == outcomes[site - 1] and site not in accepted and site not in rejected,
                        "Puddle first check used the wrong outcome")
            else:
                require(attempt == 2 and result == "P" and site in discarded, "Puddle retried the wrong site")
            if result == "F":
                rejected[site] = (step, ids)
            else:
                accepted[site] = (step, ids)
        elif name == "waste_done":
            checked, ids = rejected[site]
            require([item["id"] for item in event["droplets"]] == ids
                    and checked < min(removals[key] for key in ids) <= max(removals[key] for key in ids) == step,
                    "Puddle marked the site discarded too early")
            discarded[site] = step
        elif name == "retry_ready":
            require(discarded[site] == step, "Puddle made retry ready before both disposals")
        elif name == "all_accepted":
            require(len(accepted) == len(outcomes) and max(item[0] for item in accepted.values()) == step,
                    "Puddle opened the final Mix before all checks passed")
            last_accept = step
            products = [item["id"] for item in event["products"]]
            require(len(products) == len(outcomes), "wrong number of Puddle final products")
        else:
            raise ValueError(f"unknown Puddle trace event: {name}")

    for offset in range(2):
        key = 4 * len(outcomes) + offset
        if key in input_steps:
            require(input_steps[key] > discarded[fail_site + 1], "Puddle refilled before both disposals")
    require(removals.keys() <= {key for _, ids in rejected.values() for key in ids}, "Puddle discarded an accepted droplet")
    combine_steps = []
    for site, product in enumerate(products, 1):
        _, (a, b) = accepted[site]
        combine = commands[f"combine({a}, {b})"]
        agitate = commands[f"agitate({product - 1})"]
        if combine:
            require(len(combine) == 1 and combine[0] > last_accept, "Puddle combined before final Mix was ready")
            combine_steps.append(combine[0])
        if agitate:
            require(combine and agitate[0] > combine[0]
                    and agitate == list(range(agitate[0], agitate[0] + inputs["mix_cycles"][0] - 1)),
                    "Puddle agitate timing mismatch")
    if combine_steps:
        first_mix = min(combine_steps)
    steps = len(execution)
    if log.startswith("exit_code=0\n"):
        require(products and len(combine_steps) == len(products) and set(products) == frames[-1].keys()
                and f"Table III Puddle variable-length complete, ticks={steps}, mixed={len(products)}" in log,
                "Puddle result differs from its trace")
        return "complete", steps, last_accept, first_mix, ""

    require(f"after_step={steps}: RouteError(NoRoute" in log, "unexpected Puddle failure")
    first_checks = sum(event["event"] == "check" and event["attempt"] == 1 for event in events)
    stage = "first_checks_pending" if first_checks < len(outcomes) else "retry_check_pending"
    if last_accept:
        stage = "final_mix_pending"
    return "no_route", steps, last_accept, first_mix, stage


def main():
    rows = []
    for case, paper in PAPER.items():
        inputs = read_input(case)
        for index, (system, extension) in enumerate((("cpp", "txt"), ("puddle", "json"))):
            prefix = f"{case}_{system}"
            trace = (ROOT / "traces" / f"{prefix}.{extension}").read_text(encoding="utf-8")
            log = (ROOT / "logs" / f"{prefix}.log").read_text(encoding="utf-8-sig")
            try:
                if system == "cpp":
                    result = audit_cpp(trace, log, inputs)
                else:
                    result = audit_puddle(json.loads(trace), log, inputs)
            except (KeyError, ValueError) as error:
                raise ValueError(f"{prefix}: {error}") from error
            status, steps, accepted, mix, failure = result
            rows.append(dict(case=case, first_outcomes=inputs["outcomes"], system=system,
                             status=status, completed_steps=steps if status == "complete" else "",
                             trace_steps=steps, all_accepted_step=accepted or "", first_mix_step=mix or "",
                             pending_stage=failure, paper_steps=paper[index]))
    summary = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "summary.csv"
    with summary.open("w", encoding="utf-8", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=rows[0].keys(), lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)
    print(f"Audited {len(rows)} traces: {summary}")


if __name__ == "__main__":
    main()
