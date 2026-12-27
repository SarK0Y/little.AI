#!/usr/bin/env python3
"""Draft: repair a stored delivery plan vs replan it, after road closures.

Chess ideas mapped: the morning plan is the "prefix"; stops already driven are
fixed; a closed leg is the deviation; repair tries to stay close to the plan.
usage: plan_repair.py [--days 100] [--closures 4] [--done 0.3]
"""
import argparse, math, random, time

VEHICLES, STOPS, CAPACITY, DETOUR = 5, 50, 12, 3.0

def make_day(rng):
    return [(50.0, 50.0)] + [(rng.uniform(0, 100), rng.uniform(0, 100)) for _ in range(STOPS)]

def leg(pts, closed, a, b):
    d = math.dist(pts[a], pts[b])
    return d * DETOUR if frozenset((a, b)) in closed else d

def length(pts, closed, route):
    path = [0] + route + [0]
    return sum(leg(pts, closed, a, b) for a, b in zip(path, path[1:]))

def total(pts, closed, plan):
    return sum(length(pts, closed, r) for r in plan)

def improve(pts, closed, plan, fixed, focus=None):
    """Move a stop or reverse a segment while it helps.  fixed[v] stops of each
    route are already driven.  focus: only move these stops (local repair)."""
    plan = [r[:] for r in plan]
    while True:
        best, change = -1e-9, None
        for v, r in enumerate(plan):
            old_v = length(pts, closed, r)
            for i in range(fixed[v], len(r)):
                if focus is not None and r[i] not in focus:
                    continue
                stop, rest = r[i], r[:i] + r[i + 1:]
                for w, s in enumerate(plan):                     # relocate
                    base = rest if w == v else s
                    if w != v and len(s) >= CAPACITY:
                        continue
                    old = old_v if w == v else old_v + length(pts, closed, s)
                    for j in range(fixed[w], len(base) + 1):
                        new = base[:j] + [stop] + base[j:]
                        cost = length(pts, closed, new)
                        if w != v:
                            cost += length(pts, closed, rest)
                        if cost - old < best:
                            best = cost - old
                            change = {v: rest, w: new}
                for j in range(fixed[v], len(r)):                # reverse (2-opt)
                    a, b = sorted((i, j))
                    new = r[:a] + r[a:b + 1][::-1] + r[b + 1:]
                    gain = length(pts, closed, new) - old_v
                    if gain < best:
                        best, change = gain, {v: new}
        if change is None:
            return plan
        for v, r in change.items():
            plan[v] = r

def build(pts, closed, done):
    """Cheapest insertion of every stop not yet driven, then local search."""
    plan = [r[:] for r in done]
    fixed = [len(r) for r in done]
    left = set(range(1, len(pts))) - {s for r in done for s in r}
    while left:
        _, s, v, j = min((length(pts, closed, r[:j] + [s] + r[j:]) - length(pts, closed, r), s, v, j)
                         for s in left for v, r in enumerate(plan) if len(r) < CAPACITY
                         for j in range(fixed[v], len(r) + 1))
        plan[v].insert(j, s)
        left.remove(s)
    return improve(pts, closed, plan, fixed)

def legs(plan):
    return {frozenset(p) for r in plan for p in zip([0] + r, r + [0])}

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--days", type=int, default=100)
    ap.add_argument("--closures", type=int, default=4)
    ap.add_argument("--done", type=float, default=0.3)
    a = ap.parse_args()
    names = ("keep plan", "repair", "replan")
    stats = {n: [0.0, 0.0, 0.0, 0.0] for n in names}       # cost, longest route, ms, changed
    for day in range(a.days):
        rng = random.Random(day)
        pts = make_day(rng)
        plan = build(pts, set(), [[] for _ in range(VEHICLES)])
        fixed = [int(len(r) * a.done) for r in plan]
        done = [r[:k] for r, k in zip(plan, fixed)]
        ahead = [(x, y) for r, k in zip(plan, fixed) for x, y in zip(([0] + r + [0])[k:], (r + [0])[k:])]
        closed = {frozenset(p) for p in rng.sample(ahead, min(a.closures, len(ahead)))}
        for name in names:
            t = time.perf_counter()
            if name == "keep plan":
                new = plan
            elif name == "repair":
                new = improve(pts, closed, plan, fixed, focus={s for c in closed for s in c if s})
            else:
                new = build(pts, closed, done)
            ms = 1000 * (time.perf_counter() - t)
            row = stats[name]
            row[0] += total(pts, closed, new)
            row[1] += max(length(pts, closed, r) for r in new)
            row[2] += ms
            row[3] += 100 * len(legs(new) - legs(plan)) / len(legs(new))
    print(f"{a.days} days, {a.closures} closed legs, {a.done:.0%} of each route already driven")
    print(f"{'strategy':10s} {'distance':>9s} {'longest':>8s} {'ms':>7s} {'legs changed':>13s}")
    for name in names:
        c, l, ms, ch = (x / a.days for x in stats[name])
        print(f"{name:10s} {c:9.1f} {l:8.1f} {ms:7.1f} {ch:12.1f}%")

if __name__ == "__main__":
    main()
