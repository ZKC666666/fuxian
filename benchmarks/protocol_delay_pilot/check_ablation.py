"""按相同输入比较两个路由开关。超时只参与完成率，计时轮次不增加样本数。"""
from pathlib import Path
import sys

from evaluate_priority import key, read, save
from check_inheritance import BAYS, compare, observations, timing
from check_hybrid import inputs, read_rounds
from replay_ablation import verify_replays

A, B, C, D = ARMS = ("solo", "early", "coordinated", "hybrid")
PAIRS = ((A,B), (C,D), (A,C), (B,D), (A,D))
ARCHIVE = Path("hybrid_results")


def verify_controls(folder, cases, results):
    assert len(cases)==128 and list(read(folder/"inputs.csv"))==list(read(ARCHIVE/"inputs.csv"))
    prior = {key(r):r for r in read(ARCHIVE/"outcomes.csv")}
    assert prior.keys()==cases.keys()
    for c in cases:
        for m in (A,D):
            assert results[c][m]==int(prior[c][m]), (c,m)
    moves = {}
    for row in read(folder/"bay_moves.csv"):
        k = row["layout"],row["method"],int(row["step"]),int(row["id"])
        assert k not in moves and k[1] in ARMS
        moves[k] = row
    for m in ARMS:
        active = m in (C,D)
        assert (moves["competition",m,1,3]["actual"]=="4/2")==active
        assert (moves["competition",m,1,2]["actual"]=="6/1")==active
        for scene,duration in zip(BAYS,(14,18,-1,15)):
            f = results[scene,"bay"][m]
            assert f==(duration if active else -1)
            assert max(k[2] for k in moves if k[:2]==(scene,m))==(50 if f<0 else f)
        length = 8 if m in (B,D) else 12
        assert sum(k[:2]==("stationary",m) for k in moves)==length
        assert moves["stationary",m,length,1]["actual"]=="5/2"
    assert list(read(folder/"events.csv"))==list(read(ARCHIVE/"events.csv"))
    events = observations(folder,results,moves,D)
    counts = {}
    for r in read(folder/"decisions.csv"):
        c,m = key(r),r["method"]
        assert c in cases and m in ARMS and (c,m) not in counts
        d = {field:int(r[field]) for field in ("searches","immediate","immediate_found",
                                                "fallback","fallback_found","edges")}
        assert d["searches"]==d["immediate"]+d["fallback"]
        assert 0<=d["immediate_found"]<=d["immediate"] and 0<=d["fallback_found"]<=d["fallback"]
        if m in (A,C):
            assert not d["immediate"]
        if m in (A,B):
            assert not d["edges"]
        if m==D:
            assert d["edges"]==len(events[c])
        counts[c,m] = d
    assert len(counts)==4*len(cases)
    return prior,counts


def report(folder,cases,old,results,times,counts):
    summary, contrasts, interactions, outcomes = [], [], [], []
    for c in cases:
        outcomes.append(dict(sample="old" if c in old else "new",layout=c[0],variant=c[1],
                             n=cases[c],**{m:results[c][m] for m in ARMS}))
    for sample,keys in (("old",[c for c in cases if c in old]),
                        ("new",[c for c in cases if c not in old]),("all",list(cases))):
        common = [c for c in keys if min(results[c].values())>0]
        for scope,subset in (("all",keys),("common",common)):
            for m in ARMS:
                done = [results[c][m] for c in subset if results[c][m]>0]
                stats = timing(t for c in subset for t in times[c,m])
                usage = {f:sum(counts[c,m][f] for c in subset) for f in ("immediate","fallback","edges")}
                summary.append(dict(sample=sample,scope=scope,method=m,total=len(subset),
                                    done=len(done),steps=sum(done),**stats,**usage))
        for first,second in PAIRS:
            matched = [c for c in keys if min(results[c][first],results[c][second])>0]
            diff = compare([results[c] for c in keys],first,second)
            before,after = [sum(results[c][m] for c in matched) for m in (first,second)]
            assert before-after==diff["saved"]
            contrasts.append(dict(sample=sample,method=second,**diff,before=before,after=after,
                                  saved_pct=round(100*diff["saved"]/before,3)))
        # The marginal savings only add up on the same cases for all four arms.
        a,b,c,d = [sum(results[k][m] for k in common) for m in ARMS]
        interactions.append(dict(sample=sample,common=len(common),early_without_transfer=a-b,
                                 early_with_transfer=c-d,transfer_without_early=a-c,
                                 transfer_with_early=b-d,interaction=(c-d)-(a-b),combined=a-d))
    save(folder/"outcomes.csv",outcomes)
    save(folder/"summary.csv",summary)
    save(folder/"comparison.csv",contrasts)
    save(folder/"interaction.csv",interactions)


def main(folder):
    cases,old = inputs(folder)
    results,times = read_rounds(folder,cases,ARMS)
    prior,counts = verify_controls(folder,cases,results)
    verify_replays(folder,prior,results,counts)
    report(folder,cases,old,results,times,counts)
    print("Verified 128 matched protocols, 4 methods, 4 rounds, bay controls and 20 replays.")


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions for validation")
    main(Path(sys.argv[1]))
