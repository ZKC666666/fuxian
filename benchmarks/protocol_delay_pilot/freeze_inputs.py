"""只看布局和抽样，不读取新试验结果。"""
from pathlib import Path
import sys

from check_impact import read
from check_site_replay import ROOT, key, ports


def freeze(root):
    history = [ROOT/"preview_results"/"inputs.csv", ROOT/"cycle_results"/"fresh"/"inputs.csv"]
    past = {frozenset(ports(r).values()) for path in history for r in read(path)}
    assert len(past)==224
    layout, draws, wiring = {}, {}, {}
    sets=[("normal",768),("stress",512)]
    if (root/"dense"/"inputs.csv").exists():
        sets.append(("dense",256))
    for group,nrows in sets:
        rows=list(read(root/group/"inputs.csv"))
        assert len(rows)==len({key(r) for r in rows})==nrows
        for r in rows:
            name,draw,level=key(r)
            occupied=frozenset(ports(r).values())
            assert len(occupied)==2*r["n"] and occupied not in past, name
            assert layout.setdefault(name,occupied)==occupied
            assert draws.setdefault((name,draw),r["outcomes"])==r["outcomes"]
            assert wiring.setdefault((name,level),r["ports"])==r["ports"]
    assert all(draws[name,"draw0"]!=draws[name,"draw1"] for name in layout)
    assert len(layout)==len(set(layout.values()))==(320 if len(sets)==3 else 256)
    assert len(set(wiring.values()))==len(wiring)==(768 if len(sets)==3 else 640)
    print(len(layout),"new physical layouts distinct from 224 old layouts.")
    print("Distinct wirings",len(set(wiring.values())),"of",len(wiring))


if __name__=="__main__":
    freeze(Path(sys.argv[1]))
