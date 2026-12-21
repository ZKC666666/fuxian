"""只用导出的局部快照，独立穷举两滴所有合法的同步下一步。"""
from collections import deque
from itertools import product
from evaluate_priority import read, save, group


def point(s):
    return tuple(map(int, s.split("/")))


def apart(a, b):
    return max(abs(x-y) for x, y in zip(a, b)) >= 2


def choices(area, at, goal):
    yield at
    if at != goal:
        x, y = at
        for p in ((x-1, y), (x+1, y), (x, y-1), (x, y+1)):
            if p in area:
                yield p


def shortest(areas, old, now, goals, first):
    start = old, now
    queue = deque([start])
    parent = {start: None}
    while queue:
        state = queue.popleft()
        prev, cur = state
        if cur == goals:
            path = []
            while state:
                path.append(state[1])
                state = parent[state]
            return path[::-1]
        moves = [[p for p in choices(areas[i], cur[i], goals[i])
                  if apart(p, prev[1-i]) and apart(p, cur[1-i])] for i in range(2)]
        for nxt in product(*moves):
            if state == start and first and nxt != first:
                continue
            new = cur, nxt
            if apart(*nxt) and new not in parent:
                parent[new] = state
                queue.append(new)
    raise ValueError("冻结窗口内无解")


def verify(folder, grant):
    board = group(read(folder/"snapshot.csv"), lambda r: int(r["id"]))
    ids = grant["a"], grant["b"]
    assert set(board) == set(ids)
    areas = [{(int(r["x"]), int(r["y"])) for r in board[i]
              if r["blocked"] == r["restricted"] == "0" and int(r["cost"]) >= 0} for i in ids]

    def positions(field):
        return tuple(point(board[i][0][field]) for i in ids)

    old, now, goals = map(positions, ("previous", "current", "goal"))
    assert now == (point(grant["from_a"]), point(grant["from_b"]))
    assert apart(*old) and apart(*now)
    witness = []
    for mode, first in (("free", None), ("grant", (point(grant["to_a"]), point(grant["to_b"])))):
        path = shortest(areas, old, now, goals, first)
        assert path[0] == now and path[-1] == goals and (not first or path[1] == first)
        for t, (a, b) in enumerate(path):
            for i, p in enumerate((a, b)):
                assert p in areas[i]
                if t:
                    before = path[t-1][i]
                    assert sum(abs(u-v) for u, v in zip(p, before)) <= 1
                    assert before != goals[i] or p == before
                for past in ([old]+path[:t+1])[-3:]:
                    q = past[1-i]
                    assert abs(p[0]-q[0]) > 1 or abs(p[1]-q[1]) > 1
            witness.append(dict(mode=mode, step=t, ax=a[0], ay=a[1], bx=b[0], by=b[1]))
        print(mode, len(path)-1, path)
    save(folder/"witness.csv", witness)
