"""Find a shortest two-droplet witness from the measured end-of-step-128 state."""
import csv
import heapq
import itertools
from pathlib import Path

FOLDER = Path(__file__).resolve().parent / "case46"
IDS = (3, 4)
SIDE = 60


def point(s):
    return tuple(map(int, s.split("/")))


def separate(a, b):
    return max(abs(a[0]-b[0]), abs(a[1]-b[1])) >= 2


def load_case(rows):
    drops = {int(r["id"]): r for r in rows if r["kind"] == "drop"}
    tasks = {int(r["id"]): r for r in rows if r["kind"] == "task"}
    if set(drops) != set(IDS) or set(tasks) != set(IDS):
        raise ValueError("expected only two remaining droplets and two tasks")
    forbidden = {i: set() for i in IDS}
    for r in rows:
        if r["kind"] not in ("active", "reserved"):
            continue
        x, y = point(r["point"])
        side = int(r["previous_or_module_or_side"])
        owners = set(map(int, r["owners"].split()))
        for i in IDS:
            if r["kind"] == "reserved" and i in owners and r["id"] == tasks[i]["previous_or_module_or_side"]:
                continue
            forbidden[i].update((x+dx, y+dy) for dx in range(side) for dy in range(side))
    current = tuple(point(drops[i]["point"]) for i in IDS)
    previous = tuple(point(drops[i]["previous_or_module_or_side"]) for i in IDS)
    goals = tuple(point(tasks[i]["point"]) for i in IDS)
    return current + previous, goals, forbidden


def choices(pos, goal, blocked):
    if pos == goal:
        return [pos]  # arrival removes the routing task; this droplet now waits for its partner
    x, y = pos
    return [q for q in ((x,y), (x-1,y), (x+1,y), (x,y-1), (x,y+1))
            if 0 <= q[0] < SIDE and 0 <= q[1] < SIDE and q not in blocked]


def solve(start, goals, forbidden):
    def h(state):
        return max(abs(p[0]-g[0]) + abs(p[1]-g[1]) for p, g in zip(state[:2], goals))

    frontier = [(h(start), 0, start)]
    cost = {start: 0}
    parent = {}
    expanded = 0
    while frontier:
        _, t, state = heapq.heappop(frontier)
        if t != cost[state]:
            continue
        if state[:2] == goals:
            path = [state]
            while path[-1] != start:
                path.append(parent[path[-1]])
            return list(reversed(path)), expanded
        expanded += 1
        a, b, old_a, old_b = state
        for new_a, new_b in itertools.product(choices(a, goals[0], forbidden[3]),
                                               choices(b, goals[1], forbidden[4])):
            if not all(separate(x,y) for x,y in ((new_a,new_b), (new_a,b), (new_b,a),
                                                   (new_a,old_b), (new_b,old_a))):
                continue
            nxt = (new_a, new_b, a, b)
            if t+1 < cost.get(nxt, float("inf")):
                cost[nxt] = t+1
                parent[nxt] = state
                heapq.heappush(frontier, (t+1+h(nxt), t+1, nxt))
    raise ValueError("no feasible joint arrival")


def main():
    with (FOLDER/"snapshot.csv").open(newline="") as f:
        rows = list(csv.DictReader(f))
    with (FOLDER/"witness.csv").open("w", newline="") as f:
        out = csv.writer(f)
        out.writerow(["mode","step","a_x","a_y","b_x","b_y"])
        for mode in ("replan","retry"):
            start, goals, forbidden = load_case([r for r in rows if r["mode"] == mode])
            path, expanded = solve(start, goals, forbidden)
            for dt, state in enumerate(path):
                out.writerow([mode,128+dt,*state[0],*state[1]])
            print(mode, "minimum steps", len(path)-1, "expanded", expanded)


if __name__ == "__main__":
    main()
