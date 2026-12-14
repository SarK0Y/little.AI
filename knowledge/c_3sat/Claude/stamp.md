# Research log: goc.0 / DoU (Domino of Units)
Label: **GOC0-DOU-2026-12-10** (session with Claude; no memory/logs kept on Claude's side - this file is the record)

## Question
Does branching on the clause with the most hits that made their literal 0 (DoU) prune wrong branches sooner than goc.4's random-order pick?

## Method
goc.0.c = goc.4.c + DoU picker; same reduce / Dead_Branch / Luby restarts. Benchmarks: AIM (72), random 3-SAT ratio 4.26 at n=50/75/100/125 (10 each), n=400 (10).
Baselines: goc.4, repo DPLL (tools/dpll_solve.c), MiniSat22 (pysat), zChaff 64-bit 2007 (60 s), pure local search of sat.c.

## Findings
1. Tree size to prove UNSAT (n=75,100): 2.3x-25x fewer decisions than goc.4. The pick does reach conflicts sooner.
2. AIM: goc.0 solves 54/72 vs goc.4 43/72; at equal wall time (goc.4 with 2.5x budget) 54 vs 48. Repo DPLL solves 69/72, MiniSat 72/72.
3. Random threshold SAT instances: goc.0 fastest of the repo solvers at n=100-125 (n=125 SAT-only: 0.44 s vs DPLL 4.36 s, goc.4 2.50 s). UNSAT at n=125: only DPLL/MiniSat prove them.
4. Cost: goc.0 ~2.5x slower per work unit than goc.4 (index bookkeeping); micro-optimisations gave ~7%.
5. n=400: goc.0/goc.4 identical flip counts on every solved instance -> solved by the local-search hand-off, not by branching.
   Pure local search 7/10, MiniSat 1/10 (50 s), zChaff 1/10 (60 s), DPLL 0/10. #4, #7, #10: best 1 unsat even after 200 M flips (UNSAT unproven).
6. sat.c local search has no frozen prefix; only restart 0 starts from the goc assignment.

## Takeaways
- Hardness comes from structure, not size; some specific tasks have fast solutions even for huge CNFs. Random threshold CNFs have no structure to exploit.
- Division of labour: local search finds models at large n; goc.0/CDCL refute at moderate n.

## Open ideas
Soft-freeze goc prefix in local search; goc-seeded restarts; watched literals for goc.0; clause learning (CDCL) with the DoU pick; longer runs on n=400 #4/#7/#10.
