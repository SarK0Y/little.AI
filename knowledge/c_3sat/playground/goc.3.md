# goc / goc.2 / goc.3 — test data (2026-12-05)

All runs: `./build/3sat <cnf> --init {goc|goc.2|goc.3} --steps 0 --restarts 0 -goc-m M --out ...` on `cnf/aim/` (72 instances: 48 satisfiable `yes1`, 24 unsatisfiable `no`; n = 50/100/200). "init-only": no local search, so SAT counts measure the algorithm itself. Every SAT claim was re-verified against the CNF by an independent Python checker (not the solver's own verify).

Build: gcc 13.3, `-std=gnu11 -O2`. Unit suite (`make test`, ASan+UBSan): **184126 checks, 0 failures** (after adding goc.3 tests; 184122 before).

## 1. Summary — SAT solved of 48 satisfiable (init-only)

| m | goc | goc.2 | goc.3 | goc worst t | goc.2 worst t | goc.3 worst t | goc.3 total t |
|--:|--:|--:|--:|--:|--:|--:|--:|
| 2 | 14 | 18 | 24 | 0.005s | 0.008s | 0.013s | 0.4s |
| 4 | 23 | 24 | 30 | 0.008s | 0.013s | 0.067s | 1.3s |
| 8 | 30 | 31 | 43 | 0.044s | 0.090s | 7.446s | 78.9s |
| 12 | 36 | 36 | not run | 0.486s | 0.702s | — | — |
| 16 | 40 (*) | 40 (*) | not run | 4.05s (*) | 4.75s (*) | — | — |

(*) m=16 measured in an earlier sweep over all 72 instances (goc 40/48, 48.4s total; goc.2 40/48, 56.6s total); per-instance statuses not retained, only the unsolved lists (§4). goc.3 not run at m=12/16: up to 2^m candidates × a full plain-GOC continuation each; m=8 already costs ~75s for the 72-instance sweep.

## 2. Soundness

- SAT claims independently verified: **309** (goc, goc.2, goc.3 at the m values above); invalid assignments: **0**.
- False SAT on the 24 unsatisfiable instances: **0**. They all return UNKNOWN (incomplete by design).
- Determinism: repeated runs of goc and goc.2 at m=4 gave identical statuses on all 72 instances.
- Statuses seen: only SAT and UNKNOWN (no init errors) in the final goc.3 sweep.

## 3. Per-instance results (satisfiable instances; ✓ = SAT)

| instance | goc m2 | m4 | m8 | m12 | goc.2 m2 | m4 | m8 | m12 | goc.3 m2 | m4 | m8 |
|---|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|
| 50-1_6-yes1-1 | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| 50-1_6-yes1-2 | · | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| 50-1_6-yes1-3 | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| 50-1_6-yes1-4 | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| 50-2_0-yes1-1 | · | · | ✓ | ✓ | · | · | ✓ | ✓ | · | ✓ | ✓ |
| 50-2_0-yes1-2 | · | ✓ | ✓ | ✓ | · | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| 50-2_0-yes1-3 | · | ✓ | ✓ | ✓ | · | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| 50-2_0-yes1-4 | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| 50-3_4-yes1-1 | · | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| 50-3_4-yes1-2 | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| 50-3_4-yes1-3 | · | ✓ | ✓ | ✓ | · | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| 50-3_4-yes1-4 | · | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| 50-6_0-yes1-1 | · | ✓ | ✓ | ✓ | · | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| 50-6_0-yes1-2 | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| 50-6_0-yes1-3 | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| 50-6_0-yes1-4 | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| 100-1_6-yes1-1 | · | · | ✓ | ✓ | · | · | ✓ | ✓ | · | ✓ | ✓ |
| 100-1_6-yes1-2 | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| 100-1_6-yes1-3 | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| 100-1_6-yes1-4 | · | · | ✓ | ✓ | · | · | ✓ | ✓ | · | ✓ | ✓ |
| 100-2_0-yes1-1 | · | · | · | ✓ | · | · | · | ✓ | · | · | ✓ |
| 100-2_0-yes1-2 | · | · | · | ✓ | · | · | · | ✓ | · | · | ✓ |
| 100-2_0-yes1-3 | · | · | · | · | · | · | · | · | · | · | ✓ |
| 100-2_0-yes1-4 | · | · | · | ✓ | · | · | · | ✓ | · | · | ✓ |
| 100-3_4-yes1-1 | · | ✓ | ✓ | ✓ | · | ✓ | ✓ | ✓ | · | ✓ | ✓ |
| 100-3_4-yes1-2 | · | ✓ | ✓ | ✓ | · | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| 100-3_4-yes1-3 | · | · | ✓ | ✓ | · | · | ✓ | ✓ | ✓ | ✓ | ✓ |
| 100-3_4-yes1-4 | · | · | ✓ | ✓ | · | · | ✓ | ✓ | · | ✓ | ✓ |
| 100-6_0-yes1-1 | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| 100-6_0-yes1-2 | · | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| 100-6_0-yes1-3 | · | · | ✓ | ✓ | · | · | ✓ | ✓ | · | ✓ | ✓ |
| 100-6_0-yes1-4 | ✓ | · | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| 200-1_6-yes1-1 | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| 200-1_6-yes1-2 | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| 200-1_6-yes1-3 | · | · | · | · | · | · | · | · | · | · | ✓ |
| 200-1_6-yes1-4 | · | · | · | · | · | · | · | · | · | · | · |
| 200-2_0-yes1-1 | · | · | · | ✓ | · | · | · | ✓ | · | · | ✓ |
| 200-2_0-yes1-2 | · | · | · | · | · | · | ✓ | · | · | · | ✓ |
| 200-2_0-yes1-3 | · | · | · | · | · | · | · | · | · | · | · |
| 200-2_0-yes1-4 | · | · | · | · | · | · | · | · | · | · | · |
| 200-3_4-yes1-1 | · | · | · | ✓ | · | · | · | ✓ | · | · | ✓ |
| 200-3_4-yes1-2 | · | · | · | · | · | · | · | · | · | · | ✓ |
| 200-3_4-yes1-3 | · | · | · | · | · | · | · | · | · | · | · |
| 200-3_4-yes1-4 | · | · | · | · | · | · | · | · | · | · | · |
| 200-6_0-yes1-1 | · | · | · | · | · | · | · | · | · | · | ✓ |
| 200-6_0-yes1-2 | · | · | · | · | · | · | · | · | · | · | ✓ |
| 200-6_0-yes1-3 | · | · | · | ✓ | · | · | · | ✓ | · | · | ✓ |
| 200-6_0-yes1-4 | · | · | · | · | · | · | · | · | · | · | ✓ |

goc.2 vs goc (never loses): gains at m=2: 50-1_6-yes1-2, 50-3_4-yes1-1, 50-3_4-yes1-4, 100-6_0-yes1-2; m=4: 100-6_0-yes1-4; m=8: 200-2_0-yes1-2; m=12: none.

goc.3 vs goc.2 at m=2: goc.3 loses nothing.
goc.3 vs goc.2 at m=4: goc.3 loses nothing.
goc.3 vs goc.2 at m=8: goc.3 loses nothing.

## 4. The wall (unsolved satisfiable instances)

- goc.2 m=4: 50-2_0-yes1-1, 100-1_6-yes1-1, 100-1_6-yes1-4, 100-2_0-yes1-1, 100-2_0-yes1-2, 100-2_0-yes1-3, 100-2_0-yes1-4, 100-3_4-yes1-3, 100-3_4-yes1-4, 100-6_0-yes1-3, 200-1_6-yes1-3, 200-1_6-yes1-4, 200-2_0-yes1-1, 200-2_0-yes1-2, 200-2_0-yes1-3, 200-2_0-yes1-4, 200-3_4-yes1-1, 200-3_4-yes1-2, 200-3_4-yes1-3, 200-3_4-yes1-4, 200-6_0-yes1-1, 200-6_0-yes1-2, 200-6_0-yes1-3, 200-6_0-yes1-4
- goc.3 m=4: 100-2_0-yes1-1, 100-2_0-yes1-2, 100-2_0-yes1-3, 100-2_0-yes1-4, 200-1_6-yes1-3, 200-1_6-yes1-4, 200-2_0-yes1-1, 200-2_0-yes1-2, 200-2_0-yes1-3, 200-2_0-yes1-4, 200-3_4-yes1-1, 200-3_4-yes1-2, 200-3_4-yes1-3, 200-3_4-yes1-4, 200-6_0-yes1-1, 200-6_0-yes1-2, 200-6_0-yes1-3, 200-6_0-yes1-4
- goc.2 m=8: 100-2_0-yes1-1, 100-2_0-yes1-2, 100-2_0-yes1-3, 100-2_0-yes1-4, 200-1_6-yes1-3, 200-1_6-yes1-4, 200-2_0-yes1-1, 200-2_0-yes1-3, 200-2_0-yes1-4, 200-3_4-yes1-1, 200-3_4-yes1-2, 200-3_4-yes1-3, 200-3_4-yes1-4, 200-6_0-yes1-1, 200-6_0-yes1-2, 200-6_0-yes1-3, 200-6_0-yes1-4
- goc.3 m=8: 200-1_6-yes1-4, 200-2_0-yes1-3, 200-2_0-yes1-4, 200-3_4-yes1-3, 200-3_4-yes1-4
- goc and goc.2, m=16 (identical lists): 200-1_6-yes1-3, 200-1_6-yes1-4, 200-2_0-yes1-2, 200-2_0-yes1-3, 200-2_0-yes1-4, 200-3_4-yes1-2, 200-3_4-yes1-3, 200-3_4-yes1-4
- Notes (playground/0.md) say plain knots cracks 200-1_6-yes1-3/4 and 200-2_0-yes1-1/4 instantly; goc misses 200-1_6-yes1-3/4 and 200-2_0-yes1-4 even at m=16.

## 5. Diagnosis: where do goc failures originate? (tools/goc_trace.c)

`goc_trace` replicates goc/goc.2 round logic and, after each adopted chain, asks an exact DPLL whether the known assignment still extends to a model. Cross-check: its goc/goc.2 outcomes matched the real solver on 48/48 satisfiable instances at m=4.

Logic: closure only deduces forced values, so a wrong chain can only come from the guessed top-m values; if `known` is still extendable, goc cannot get stuck. So every failure has a first round whose adopted chain no model agrees with.

| m | goc failures | first inconsistent round = 1 | round-1 variants consistent with a model | adopted − correct chain length (min / median / max) | goc.2 fallback rescues |
|--:|--:|--:|--:|--:|--:|
| 4 | 25 | 25 (100%) | exactly 1 in 25/25 | n/a (not recorded) | 1 |
| 8 | 18 | 18 (100%) | exactly 1 in 18/18 | 1 / 9 / 32 | 1 |
| 12 | 12 | 12 (100%) | exactly 1 in 12/12 | 1 / 13 / 57 | 0 |

AIM `yes1` = unique solution, so exactly one of the round-1 variants is right; it is never the longest chain. (m=16 not traced: exact check of 65,536 variants too slow.)

### m=4, goc failures (trace)

| instance | non-dead r1 variants | consistent r1 variants | adopted chain consistent | goc.2 fallback consistent | goc.2 result |
|---|--:|--:|:-:|:-:|---|
| 100-1_6-yes1-1 | 6 | 1 | no | no | FAIL (first bad round 1) |
| 100-1_6-yes1-4 | 16 | 1 | no | no | FAIL (first bad round 1) |
| 100-2_0-yes1-1 | 16 | 1 | no | no | FAIL (first bad round 1) |
| 100-2_0-yes1-2 | 16 | 1 | no | no | FAIL (first bad round 1) |
| 100-2_0-yes1-3 | 16 | 1 | no | no | FAIL (first bad round 1) |
| 100-2_0-yes1-4 | 16 | 1 | no | no | FAIL (first bad round 1) |
| 100-3_4-yes1-3 | 6 | 1 | no | no | FAIL (first bad round 1) |
| 100-3_4-yes1-4 | 10 | 1 | no | no | FAIL (first bad round 1) |
| 100-6_0-yes1-3 | 6 | 1 | no | no | FAIL (first bad round 1) |
| 100-6_0-yes1-4 | 10 | 1 | no | yes | SAT |
| 200-1_6-yes1-3 | 16 | 1 | no | no | FAIL (first bad round 1) |
| 200-1_6-yes1-4 | 16 | 1 | no | no | FAIL (first bad round 1) |
| 200-2_0-yes1-1 | 16 | 1 | no | no | FAIL (first bad round 1) |
| 200-2_0-yes1-2 | 10 | 1 | no | yes | FAIL (first bad round 2) |
| 200-2_0-yes1-3 | 16 | 1 | no | no | FAIL (first bad round 1) |
| 200-2_0-yes1-4 | 16 | 1 | no | no | FAIL (first bad round 1) |
| 200-3_4-yes1-1 | 14 | 1 | no | no | FAIL (first bad round 1) |
| 200-3_4-yes1-2 | 13 | 1 | no | no | FAIL (first bad round 1) |
| 200-3_4-yes1-3 | 16 | 1 | no | no | FAIL (first bad round 1) |
| 200-3_4-yes1-4 | 16 | 1 | no | no | FAIL (first bad round 1) |
| 200-6_0-yes1-1 | 16 | 1 | no | no | FAIL (first bad round 1) |
| 200-6_0-yes1-2 | 16 | 1 | no | no | FAIL (first bad round 1) |
| 200-6_0-yes1-3 | 16 | 1 | no | no | FAIL (first bad round 1) |
| 200-6_0-yes1-4 | 16 | 1 | no | no | FAIL (first bad round 1) |
| 50-2_0-yes1-1 | 16 | 1 | no | no | FAIL (first bad round 1) |

Only 2/25 fallback chains were consistent: 100-6_0-yes1-4 (rescued) and 200-2_0-yes1-2 (consistent, but went wrong again in round 2 of the fallback branch).

| instance (m=10) | result    | time |
| --------------- | --------- | ---- |
| 200-1_6-yes1-4  | SAT       | 5.0s |
| 200-3_4-yes1-3  | SAT       | 3.8s |
| 200-3_4-yes1-4  | SAT       | 1.7s |
| 200-2_0-yes1-3  | UNKNOWN   | 31s  |
| 200-2_0-yes1-4  | timed out | >50s |

## 6. The fix: goc.3 (src/goc.3.c)

Round 1 keeps every non-dead chain as (combo, chain length), sorts longest-first (tie: combo id), and continues each with plain GOC (rounds 2+) until one ends SAT. If none does, output = plain GOC's final state. Memory: O(2^m) pairs, chains re-derived on demand.

**Bug found during testing (fixed):** first version shared one `order[]` array with the plain-GOC continuation, which re-sorts it each round; later candidates were then re-derived with the wrong variable order, closure failed, init returned false ("out of memory" message). Symptom: goc.3 *worse* than goc.2 at m=8 (30 vs 31) despite trying a superset of candidates. Fix: private `order1` copy. First-version numbers (m=2/4/8: 21/24/30) were invalid and are superseded by §1.

## 7. Residual failures of goc.3 are the same flaw one round later

goc.3 m=8 unsolved: 200-1_6-yes1-4, 200-2_0-yes1-3, 200-2_0-yes1-4, 200-3_4-yes1-3, 200-3_4-yes1-4. For each, the correct round-1 chain exists and plain GOC from it gets STUCK with **first inconsistent round = 2** (rounds run: 3, 3, 1, 1, 1). I.e. "adopt the longest" picks a wrong chain again at round 2.

## 8. Caveats

- AIM `yes1` has a unique solution; with many solutions several round-1 variants are correct and later-round failures would dominate differently.
- Plain `knots` baseline is inconclusive: init-only, `--steps 0`, 4s timeout gave 22/48 SAT and timed out on the other 26 (slow, not necessarily failing); it also hung >120s on an unsatisfiable instance (aim-100-1_6-no-1) with `--steps 0`. Outside goc scope.
- goc.2 dead branch: `if (first_round && second_chain > 0) break;` inside `best_chain == 0` can never run (second_chain ≤ best_chain). Harmless; comment misleading.
- Timings are single-run wall clock on a shared container; treat as relative.

## 9. Next

- goc.4: try-all-chains backtracking at every round (DFS), node-capped; exhaustion would prove UNSAT (the `-no-` instances).
- Re-test round-1 selection criteria other than raw chain length.
- Portfolio: goc.3 then knots on the residual 200-var instances.
