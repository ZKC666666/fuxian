"""独立新分支的原策略与锁定选择配对核验。"""
from check_impact import read, write
from check_site_replay import key
from check_swap import compare
from freeze_choice import choose
from verify_order import FOLDER, verify_order


def summary(label, rows):
    pairs=[(key(r),r["R"],r["S"]) for r in rows]
    return dict(group=label, inputs=len(rows), chosen=sum(r["tick"]>0 for r in rows),
                swapped=sum(r["swaps"] for r in rows),done_R=sum(r["R"]>0 for r in rows),
                done_S=sum(r["S"]>0 for r in rows), repeated=sum(r["repeat"] for r in rows),
                capped_R=sum(r["R"] if r["R"]>0 else 500 for r in rows),
                capped_S=sum(r["S"] if r["S"]>0 else 500 for r in rows), **compare(pairs,"order"))


def main():
    old=verify_order()
    fixed=(FOLDER/"locked.txt").read_text(encoding="utf8")
    assert fixed==choose()
    targets={}
    for line in fixed.splitlines():
        layout,level,tick,a,b=line.split()
        targets[layout,level]=(int(tick),int(a),int(b))
    inputs,draws={},{}
    for r in read(FOLDER/"hold_inputs.csv"):
        k=key(r)
        layout,draw,level=k
        assert k not in inputs and draw in ("hold0","hold1","hold2","hold3")
        assert r["ports"]==old[layout,"draw0",level]["ports"]
        assert len(r["outcomes"])==r["n"] and set(r["outcomes"])<=set("OW")
        assert draws.setdefault((layout,draw),r["outcomes"])==r["outcomes"]
        r["repeat"]=int(any(r["outcomes"]==old[layout,"draw"+str(i),level]["outcomes"] for i in range(4)))
        inputs[k]=r
    assert len(inputs)==512 and len(draws)==256
    matched={}
    for r in read(FOLDER/"validation.csv"):
        k=key(r)
        layout,draw,level=k
        assert k not in matched and (r["tick"],r["a"],r["b"])==targets[layout,level]
        assert r["tick"]<r["first_detect"] and r["swaps"] in (0,1)
        if not r["swaps"]:
            assert r["R"]==r["S"]
        r["repeat"]=inputs[k]["repeat"]
        matched[k]=r
    assert matched.keys()==inputs.keys()
    rows=list(matched.values())
    groups=[summary("all",rows)]
    for panel in (1,2):
        groups.append(summary("panel"+str(panel),[r for r in rows if 1+(int(r["layout"][-2:])>=16)==panel]))
    for n in (15,16):
        groups.append(summary(str(n),[r for r in rows if inputs[key(r)]["n"]==n]))
    groups.append(summary("nonrepeat",[r for r in rows if not r["repeat"]]))
    write(FOLDER/"validation_summary.csv",groups)
    print("Validated",len(rows),"test inputs with",len(set((l,d) for (l,_),d in draws.items())),
          "distinct layout/outcome combinations")


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("Assertions must be enabled")
    main()
