"""只读取输入，与历史 736 套入口集合及本轮其他布局比较。"""
from pathlib import Path
import sys
from check_impact import read
from check_site_replay import ROOT, ports, key


def historical_layouts():
    paths = [ROOT/"preview_results"/"inputs.csv",ROOT/"cycle_results"/"fresh"/"inputs.csv"]
    for folder in ("choice_results","prediction_results"):
        paths.extend((ROOT/folder).glob("*/inputs.csv"))
    history = {frozenset(ports(r).values()):r["layout"] for path in paths for r in read(path)}
    assert len(history)==736
    return history


def verify(root):
    history=historical_layouts()
    layouts, wiring, outcomes = {},{},{}
    overlap = set()
    for g,count in (("normal",384),("stress",256),("dense",256)):
        rows = list(read(root/g/"inputs.csv"))
        assert len(rows)==len({key(r) for r in rows})==count
        for r in rows:
            layout,draw,level = key(r)
            cells = frozenset(ports(r).values())
            assert len(cells)==2*r["n"]
            assert layouts.setdefault(layout,cells)==cells
            previous = history.setdefault(cells,layout)
            if previous!=layout:
                overlap.add((layout,previous))
            assert wiring.setdefault((layout,level),r["ports"])==r["ports"]
            assert outcomes.setdefault((layout,draw),r["outcomes"])==r["outcomes"]
            assert len(r["outcomes"])==r["n"]
    assert not overlap, sorted(overlap)
    assert len(layouts)==96 and len(history)==832
    assert len(set(wiring.values()))==len(wiring)==224 and len(outcomes)==384
    print("96 new layouts, 224 distinct wirings, 896 inputs")
    return history


if __name__=="__main__":
    verify(Path(sys.argv[1]))
