"""运行前按入口坐标集合检查物理布局，接线和分支不会制造新布局。"""
import csv
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT/"adaptive_results"


def footprints(path: Path) -> dict:
    layouts = {}
    with path.open(encoding="utf-8-sig", newline="") as stream:
        for r in csv.DictReader(stream):
            if r.get("n") not in ("15","16") or not r.get("ports"):
                continue
            ports = tuple(sorted(v.split("=")[-1] for v in r["ports"].split()))
            if len(ports) == 2*int(r["n"]):
                layouts[r["layout"]] = ports
    return layouts


def check() -> None:
    history = set()
    for path in ROOT.glob("**/inputs.csv"):
        if path.parent!=OUT and "out" not in path.parts:
            history.update(footprints(path).values())
    assert len(history)>=32
    path = OUT/"inputs.csv"
    layouts = footprints(path)
    assert len(layouts)==32 and len(set(layouts.values()))==32
    assert not history.intersection(layouts.values()), "overlap with earlier layout"
    with path.open(newline="") as f:
        rows = list(csv.DictReader(f))
    assert len(rows)==1024
    wires, draws = defaultdict(set),defaultdict(dict)
    for r in rows:
        ports = tuple(sorted(p.split("=")[1] for p in r["ports"].split()))
        assert ports==layouts[r["layout"]] and len(set(ports))==2*int(r["n"])
        wires[r["layout"]].add(r["ports"])
        draws[r["layout"],r["variant"]][r["level"]] = r["outcomes"]
    assert all(len(v)==2 for v in wires.values())
    assert len(draws)==512 and all(v["reverse"]==v["random"] for v in draws.values())
    print("checked 32 new layouts across",len(history),"historical coordinate sets and 1024 new inputs")


if __name__=="__main__":
    check()
