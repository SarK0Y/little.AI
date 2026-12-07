# GOC.4 (src/goc.4.c) — implementation of notes/goc.4.spec.md

Replaces the earlier goc.3-ladder version of goc.4.

How the spec's terms are implemented:
- Set all vars randomly: random base assignment (seeded from the solver seed).
- Take var x randomly, two branches x=0 then x=1: random static variable order; the first
  unhit variable is branched. `-DG4_FOCUS=1` instead takes a random unhit variable of a random
  rogue clause (still complete; off by default to stay literal).
- Hit: the variable is fixed (by a branch or by a reduction) -> counted on every clause holding it.
- Rogue: clause false under (base + hits). Tracked incrementally (ntrue per clause, rogue set).
- Reduction: all hits but one, every hit making its literal false -> the last literal is forced true.
  (3-SAT: two hits both false.)
- Verify: all variables of a clause hit and clause still false -> Dead_Branch (sound: a model
  satisfies every clause); no rogue clause -> SAT; else Grow_Branch_Further.
- All branches dead -> UNSAT; work budget (G4_BUDGET = 5e7 clause visits) spent -> Timeout and the
  fewest-rogue assignment seen is handed to local search.
- Clauses are normalised first (duplicate literals merged, tautologies dropped); unit clauses are
  reducible with zero hits; an empty clause is UNSAT.

Restarts: the DFS is restarted from a fresh random base/order with Luby-scheduled slices
(unit G4_SLICE0 = 1e4 clause visits, grow <= 0 selects Luby; grow > 1 geometric; grow == 1 fixed slice,
which is NOT complete). Slices grow without bound, so UNSAT proofs stay complete. Memory is flat
(one frame per variable; the structures are built once and only reset on restart).

Interface: solver_init_goc4 returns -1 OOM, 0 UNSAT proven (solver reports SOLVE_UNSAT), 1 assignment set.

Measured on AIM (playground/goc.3.md sections 14-15): sound and complete, exponential without
restarts; with Luby restarts 31/48 satisfiable (25 without), 6/24 UNSAT proofs. Random branching with unit
propagation only has no pruning beyond the 3-hit rule.
