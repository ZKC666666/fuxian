"""只从首批四份回放选定早期的一次通行机会。不得读取复核批次的分支。"""
from collections import defaultdict
from check_impact import read
from verify_order import FOLDER


def choose():
    wires = defaultdict(list)
    for r in read(FOLDER/"early_draws.csv"):
        score = sum(r["draw"+str(i)] for i in range(4))
        wires[r["layout"],r["level"]].append((score,r))
    assert len(wires)==128
    lines=[]
    for (layout,level),rows in sorted(wires.items()):
        score,selected = max(rows,key=lambda x:(x[0],-x[1]["index"]))
        event = [selected[f] for f in ("tick","a","b")] if score>0 else [0,0,0]
        lines.append(" ".join(map(str,[layout,level,*event])))
    return "\n".join(lines)+"\n"


if __name__=="__main__":
    with (FOLDER/"locked.txt").open("w",encoding="utf8",newline="\n") as out:
        out.write(choose())
