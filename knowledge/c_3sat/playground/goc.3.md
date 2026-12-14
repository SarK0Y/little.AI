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

## 10. Acidic GOC (src/acidic.goc.c): goc.3 + acid.3 dissolver

Design: each variant goes closure -> dissolve (acid.3 helpers reused verbatim: unit propagation + resolution `(x v A)(-x v A) => A`, parents killed, equivalence-preserving) -> closure, to a fixpoint (max 4 iterations); `complete` (reduced formula empty) -> fill unknowns with false and verify. Candidates and continuation as in goc.3. Optional `-DAG_REDUCED_ORDER=1`: rank next round's top-m variables by occurrences in the reduced formula.

### SAT of 48 satisfiable, init-only (independently verified, 0 bad, 0 false SAT)

| m | goc.3 | acidic.goc, original ordering (default) | acidic.goc, reduced ordering |
|--:|--:|--:|--:|
| 2 | 24 | **25** (gains 100-1_6-yes1-1, loses none) | 15 (gains 2, loses 11) |
| 4 | 30 | 30 (gains none, loses none) | 26 (gains 2, loses 6) |

Time (m=2 / m=4): goc.3 0.4s / 1.3s over 72 instances; reduced ordering 7.6s / 31.6s over 72; original ordering 3.2s / 15.9s over the 48 satisfiable only. Slowdown roughly 8-12x for the default variant.
Ablation reading: reduced ordering is what causes the losses (different top-m sets, not a superset of goc.3); the dissolver alone never loses an instance goc.3 solves, so it is not unsound.

### What the dissolver actually adds (tools/ag_probe.c, round 1, all 48 satisfiable instances)

| m | variants | dead by closure | dead ONLY by dissolve | alive | alive with extra forced literals | unsound kills |
|--:|--:|--:|--:|--:|--:|--:|
| 4 | 768 | 336 | 16 | 416 | 21 | 0 |
| 8 | 12288 | 8117 | 240 | 3931 | 451 | 0 |

By size at m=8 (extra dead by dissolve / extra-forced survivors): n=50: 152 / 0; n=100: 6 / 138; n=200: 82 / 313. "Unsound kills" = a variant declared dead although an exact DPLL says it extends to a model.
Single probes at m=6: aim-100-2_0-yes1-1 and aim-200-2_0-yes1-3: 0 dead by closure, 0 by dissolve, 0 extra forced.

### The 5 residual goc.3 failures (m=8), 50s cap

acidic.goc m=8: 200-1_6-yes1-4 UNKNOWN 17.0s; 200-2_0-yes1-3 timeout; 200-2_0-yes1-4 timeout; 200-3_4-yes1-3 UNKNOWN 11.6s; 200-3_4-yes1-4 UNKNOWN 31.5s. None solved.
For comparison, goc.3 m=10 (50s cap): 200-1_6-yes1-4 SAT 5.0s; 200-3_4-yes1-3 SAT 3.8s; 200-3_4-yes1-4 SAT 1.7s; 200-2_0-yes1-3 UNKNOWN 31.2s; 200-2_0-yes1-4 timeout.

### Conclusions

- Dissolver is sound but nearly inert on AIM random 3-SAT: after ~8-10 assignments there are almost no clause pairs identical except the pivot literal, so resolution rarely fires; it only prunes where closure already nearly conflicts (small n).
- No SAT gain over goc.3 at m=4, 8-12x cost. Raising m on goc.3 is the better lever.
- Not tried: acid.3's vote-driven (warmup baddymove) value ordering for candidates; chain length is ~uninformative for ranking (section 5), votes might not be.
- Not done: acidic.goc m=8 on all 48 (est. >10 min), m>=12.

## 11. Can a wrong round-1 branch have fewer rogues than the correct one? (tools/goc_trace.c)

Rogue = clause unsatisfied under the variant's chain. Two counts per non-dead round-1 variant: **partial** (clause has no true literal among known values) and **filled** (unknowns set false). "Correct" = the variant an exact DPLL says extends to the unique model. Instances = satisfiable ones where round 1 is not already SAT.

| m | instances | filled: some wrong branch has FEWER rogues | filled: correct strictly fewest | filled: mean share of wrong branches beating correct | partial: some wrong fewer | partial: correct strictly fewest | partial: mean share beating |
|--:|--:|--:|--:|--:|--:|--:|--:|
| 4 | 30 | 22 | 3 | 0.31 | 24 | 4 | 0.36 |
| 8 | 21 | 19 | 1 | 0.34 | 18 | 3 | 0.43 |
| 12 | 12 | 11 | 0 | 0.27 | 12 | 0 | 0.41 |

Reading: yes, wrong branches routinely have fewer rogues, so rogue count cannot prune or pick a branch. As an ordering signal, filled rogues is weakly informative (correct sits in the top ~30% on average vs ~48% for chain length, section 5); partial rogues tracks chain length and is no better. Single example: aim-200-2_0-yes1-3 m=4 has the correct branch strictly best on filled rogues (60, no ties) but 8 wrong branches beat it on partial rogues (correct 387).
Caveat: m=12 covers only 12 instances (the rest were round-1 SAT or exceeded the 40s trace cap and were skipped, count not recorded).
Side finding (aborted gray-block probe): default knots on all 72 AIM instances never calls mark_gray (0 gray blocks, every instance one pool, 50/72 loop until a 300k-iteration cap).

### 11b. Correction: rogues vs unset clauses (same tracer, m=4 / 8 / 12; 30 / 21 / 12 instances)

Section 11's "partial" and "filled" counts conflated falsified clauses with unset ones (and "filled" with an arbitrary unknown=false fill). Split per variant by clause state under the chain:

| class | wrong has fewer than correct (instances) | correct <= all wrong | mean share of wrong beating correct |
|---|---|---|---|
| falsified (all literals false) | 0/30, 0/21, 0/12 (all ties) | 30/30, 21/21, 12/12 | 0.00 / 0.00 / 0.00 |
| unset, 1 open literal | 0/30, 0/21, 0/12 (all ties) | all | 0.00 / 0.00 / 0.00 |
| unset, 2 open literals (residual binary) | 21/30, 18/21, 12/12 | 9/30, 3/21, 0/12 | 0.35 / 0.43 / 0.62 |
| unset, 3 open literals (untouched ternary) | 23/30, 18/21, 12/12 | 7/30, 3/21, 0/12 | 0.32 / 0.41 / 0.40 |

- True rogues (falsified clauses) are 0 for every variant that survives closure, correct or wrong: closure kills a variant at the first falsified clause. A rogue count therefore cannot discriminate branches; wrong branches show no rogue yet.
- Unset-ternary count tracks chain length; unset-binary count is ~chance (worse at m=12).
- **Section 11's conclusion that filled rogues is a weak useful ordering signal is withdrawn**: it is not reproduced by the clean breakdown. Likely a fill artifact (unknown=false), cause not investigated.
- Single example aim-200-2_0-yes1-3 m=4: falsified 0, unit 0 for all 16 variants; binary residual correct 13 (nothing fewer, 7 ties); ternary 374 (8 wrong fewer).

### 11c. Pure rogues only (falsified clauses of a COMPLETE assignment), at each branch's end state

Method (tools/goc_trace.c `final`): for every non-dead round-1 candidate, continue plain GOC (rounds 2+); take the assignment it ends with, unknowns set false (what the solver would output); pure rogues = clauses with every literal false. Unset clauses are not counted. Correct = the candidate DPLL says extends to the unique model. Instances: satisfiable, round 1 not already SAT.

| m | instances | correct branch ends SAT | correct branch ends STUCK | wrong branches that reach SAT | STUCK: wrong has fewer pure rogues | STUCK: correct <= all wrong | mean share of wrong beating correct |
|--:|--:|--:|--:|--:|--:|--:|--:|
| 4 | 30 | 12 | 18 | 0 | 13/18 | 5/18 (strictly fewest 1) | 0.31 |
| 8 | 21 | 16 | 5 | 0 | 5/5 | 0/5 | 0.32 |

(consistency: m=4 SAT total 30 = 18 round-1 + 12; m=8 total 43 = 27 + 16.)
Correct-branch rogues / best wrong-branch rogues, m=4 (STUCK cases): 100-2_0-yes1-1 9/8, 100-2_0-yes1-2 21/13, 100-2_0-yes1-3 24/18, 100-2_0-yes1-4 24/15, 200-1_6-yes1-3 20/18, 200-1_6-yes1-4 24/26, 200-2_0-yes1-1 42/30, 200-2_0-yes1-2 14/14, 200-2_0-yes1-3 36/30, 200-2_0-yes1-4 39/39, 200-3_4-yes1-1 70/66, 200-3_4-yes1-2 82/66, 200-3_4-yes1-3 82/67, 200-3_4-yes1-4 86/72, 200-6_0-yes1-1 143/135, 200-6_0-yes1-2 142/142, 200-6_0-yes1-3 141/135, 200-6_0-yes1-4 134/134.
m=8 (STUCK cases): 200-1_6-yes1-4 17/16, 200-2_0-yes1-3 34/20, 200-2_0-yes1-4 38/8, 200-3_4-yes1-3 82/58, 200-3_4-yes1-4 80/68.

Reading: rogues cannot identify the correct branch (a winning branch has 0, so it is only "fewest" when already won). Wrong branches regularly end with fewer rogues than a stuck correct branch, so a least-rogue stuck branch is a better fallback starting assignment than goc.3's current "longest candidate's state". Not yet tested for effect on final solve rate.

### 11d. Why a correct start can end with MORE rogues (tools/goc_trace.c `branches`, true model from exact DPLL)

Per branch end state: known = assigned vars, mistakes = known vars whose value differs from the unique model, rogues = pure rogues (unknowns filled false).

| m | instances | stuck branches: mean Spearman(rogues, #known) | mean Spearman(rogues, #mistakes) | correct branch stuck in | wrong values among its known vars | same, wrong branches | share of wrong branches with fewer mistakes than correct |
|--:|--:|--:|--:|--:|--:|--:|--:|
| 4 | 30 | -0.61 | -0.37 | 18 | 36% | 52% | 0.33 |
| 8 | 21 | -0.73 | -0.44 | 5 | 31% | 53% | 0.40 |

- Good start does mean less wrongdoing by RATE (36% / 31% vs 52% / 53%, near coin-flip for wrong branches; the correct round-1 chain is all-right and dilutes its own rate).
- But the correct branch ends stuck because round 2 adopted a wrong chain; implications of a wrong assumption are not forced by the formula, so they are mostly wrong.
- Rogue count is dominated by depth (fewer unknowns filled with false), not by correctness; it correlates negatively with mistakes. A deeper wrong branch can beat a shallower correct one.
- Example aim-200-2_0-yes1-3 m=4 (16 branches): correct branch known 88, mistakes 66, rogues 36; deepest branch known 112, mistakes 57, rogues 30. (Outlier vs the 36% mean for the correct branch.)
- Consequence for 11c: "least-rogue stuck branch" = deepest branch; still a plausible local-search start (fewer falsified clauses) but NOT evidence of being closer to the model. Untested.

## 11e. Round 1 only (no continuation) — supersedes the withdrawal in 11b

Per non-dead round-1 variant (tools/goc_trace.c `round`): known = chain length, mistakes = known values differing from the unique model (exact DPLL), rogues = pure rogues with unknowns filled false. Unique solutions are balanced (mean 0.49 true, range 0.40-0.58 over 30 instances), so the false-fill gives no free agreement.

Wrong branches: mean mistakes 3.0 / 5.9 / 8.8 (m=4/8/12), always >= 1 by definition. Correct branch: 0 mistakes.

| m | instances | wrong branches beating correct on rogues, depth uncontrolled | same-length wrong branches | wrong fewer | tie | correct fewer |
|--:|--:|--:|--:|--:|--:|--:|
| 4 | 29 | 106/349 (0.30) | 146 in 23 inst | 43 | 34 | 69 |
| 8 | 20 | 1501/3722 (0.40) | 806 in 17 inst | 259 | 110 | 437 |
| 12 | 12 | 4158/19716 (0.21) | 2038 in 12 inst | 247 | 166 | 1625 |

Expected fraction of WRONG candidates tried before the correct one (ties split):

| m | chain length (goc.3 now) | rogues asc | rogues asc, tie -> longer |
|--:|--:|--:|--:|
| 4 | 0.50 | 0.42 | 0.43 |
| 8 | 0.50 | 0.43 | 0.44 |
| 12 | 0.42 | 0.32 | 0.34 |

- Round-1 depth confound confirmed as the culprit in 11c/11d: end states include the round-2 mistake and depth-driven fill effects; at round 1 with equal chain length the correct branch wins on rogues in 47% / 54% / 80% of comparisons (m=4/8/12).
- Mechanism (likely, not isolated): each wrong value satisfies fewer clauses than the true value. Unset-class counts (11b) carry no signal, which is why 11b looked like "no signal"; its "fill artifact" explanation was never tested and is now rejected.
- Still unusable as a filter/pruner: in nearly every instance some wrong branch has fewer rogues than the correct one. Usable only as an ordering: ~15-25% fewer candidates tried on average. Orderings only; results unchanged.
- Not done: wiring the rogue ordering into goc.3 and timing it; m>=16.

## 12. Does the rogue gap grow with each round? (tools/goc_trace.c `path`, `look`)

Tested two readings of "gap grows with each next round". Neither is confirmed.

**(a) Round by round on the CORRECT path** (compare the correct candidate with the wrong ones at each round; expected share of wrong candidates tried before the correct one if ordered by fewest rogues, ties split):

| m | round 1 | round 2 | round 3 | round 4 |
|--:|--:|--:|--:|--:|
| 4 | 0.42 (n=29) | 0.49 (n=20) | 0.35 (n=11) | 0.58 (n=5) |
| 8 | 0.43 (n=20) | 0.42 (n=6) | - | - |

Flat. Mean rogue excess of wrong candidates over the correct one (m=4): 1.65, 0.62, 0.93, -0.48 (shrinks).

**(b) Lookahead**: advance every round-1 branch t more plain-GOC rounds, compare rogues among branches still alive (correct branch already SAT excluded, since 0 rogues is trivial):

| m | t=0 | t=1 | t=2 | t=3 | t=4 |
|--:|--:|--:|--:|--:|--:|
| 4 | 0.42 (n=29) | 0.47 (n=20) | 0.53 (n=15) | 0.51 (n=10) | 0.43 (n=5) |
| 8 | 0.43 (n=20) | 0.28 (n=6) | 0.07 (n=2) | 0.07 (n=2) | - |

m=4 flat; m=8 falls but rests on 6 then 2 instances (by t=1 the correct branch is usually SAT: 15 of 21). Not enough to claim a growing gap. Including SAT-reaching correct branches inflates it (0.43 -> 0.09 -> 0.01), a trivial effect. No lookahead gear was built.

## 13. [SUPERSEDED — goc.4.c was overridden by the spec in section 14] old goc.4: ladder + rogue-ordered candidates + least-rogue fallback

Init-only, all 72 instances, every SAT independently verified (0 bad, 0 false SAT):

| | SAT of 48 | worst | total | unsolved |
|---|--:|--:|--:|---|
| goc.3 m=8 | 43 | 7.45s | 78.9s | 200-1_6-yes1-4, 200-2_0-yes1-3, 200-2_0-yes1-4, 200-3_4-yes1-3, 200-3_4-yes1-4 |
| goc.4 cap 8 | 43 | 6.85s | 68.6s | same five (no gains, no losses) |

Cap 10 on the five (50s limit): goc.4: 200-1_6-yes1-4 SAT 5.0s; 200-2_0-yes1-3 UNKNOWN 37.4s; 200-2_0-yes1-4 timeout; 200-3_4-yes1-3 SAT 10.7s; 200-3_4-yes1-4 SAT 25.9s. goc.3 m=10: 5.0s / UNKNOWN 31.2s / timeout / 3.8s / 1.7s. The ladder pays for the failed lower levels (and the rogue order may rank the correct branch later than longest-first did in those cases).

Fallback assignment (unsatisfied clauses in the output assignment, init-only m=8, unsolved instances):

| set | goc.3 mean | goc.4 mean | goc.4 better / equal / worse |
|---|--:|--:|--:|
| 24 unsatisfiable | 15.9 | 4.4 | 22 / 2 / 0 |
| 5 satisfiable, unsolved | 56.4 | 34.0 | 5 / 0 / 0 |

Per instance (goc.3 -> goc.4): 200-1_6-yes1-4 28->16, 200-2_0-yes1-3 54->20, 200-2_0-yes1-4 38->8, 200-3_4-yes1-3 81->58, 200-3_4-yes1-4 81->68. This is partly by construction (minimum over all branches).

Full solver with default local search on the five (init m=8, 40s limit): outcomes and step counts identical for goc.3 and goc.4 (SAT at 128,589 and 102,073 steps for 200-3_4-yes1-3/4, the other three UNKNOWN after 2.1M steps). Cause: those SAT results come from restart 1, and restarts after 0 do not use the goc init. So no measurable benefit of the better fallback start on these five; restart 0 failed from both starts.

Unit tests: 184,134 checks, 0 failures (goc.4 cases added: SAT model; UNSAT formula returns an assignment with exactly 1 unsatisfied clause).

## 14. goc.4 rewritten from notes/goc.4.spec.md (src/goc.4.c overridden)

Algorithm (details and term mapping in notes/goc.4.md): random base assignment; branch on a variable (x=0, then x=1; random static order); a *hit* = variable fixed; reduction = all-but-one hit and all hits false -> last literal forced; Verify: all vars of a clause hit and clause still false -> Dead_Branch, no rogue clause -> SAT, else grow; all branches dead -> UNSAT; work budget (5e7 clause visits) spent -> Timeout with the fewest-rogue assignment. Complete and sound by construction (a model satisfies every clause). Interface: -1 OOM / 0 UNSAT proven (solver reports UNSAT) / 1 assignment set.

### End-to-end, AIM, init-only (`--init goc.4 --steps 0 --restarts 0`, default seed, every SAT verified independently)

| set | SAT | UNSAT proven | UNKNOWN (budget) | invalid models | wrong verdicts |
|---|--:|--:|--:|--:|--:|
| 48 satisfiable | 29 | 0 | 19 | 0 | 0 |
| 24 unsatisfiable | 0 | 5 | 19 | - | 0 |

By size: n=50 sat 16/16; n=50 unsat 5 proven, 3 unknown; n=100 sat 9/16, n=100 unsat 0/8; n=200 sat 4/16, n=200 unsat 0/8. Total 13.1s for 72 runs, worst 0.53s.

### Probe (tools/goc4_probe.c, seed 1, same budget): literal vs `-DG4_FOCUS=1`

| variant | satisfiable SAT | unsatisfiable UNSAT proven | soundness violations |
|---|--:|--:|--:|
| literal (random var, default) | 25 | 7 | 0 |
| focus (random unhit var of a random rogue clause) | 25 | 8 | 0 |

Seeds 1-4, satisfiable solved of 48 at budget 5e7: literal [25, 27, 26, 25] mean 25.8; focus [25, 28, 28, 26] mean 26.8. Focus is a marginal gain, so it stays off (literal spec).
Note: probe seed 1 and the CLI's default seed give different counts (25 vs 29 SAT): the random base/order matters by about +-2-4 solves.

### Scaling (large budgets, probe, seed 1)

| instance | variant | result | decisions | clause visits | time |
|---|---|---|--:|--:|--:|
| aim-50-1_6-no-1 | literal | UNSAT | 71,290 | 2.5e6 | 0.02s |
| aim-100-2_0-no-2 | literal | TIMEOUT at 2e9 | 33.8M | 2e9 | 9.2s |
| aim-100-2_0-yes1-1 | literal | TIMEOUT at 2e9 | 15.1M | 2e9 | 15.0s |
| aim-100-2_0-yes1-1 | focus | SAT at 5e8 limit | 282,108 | 3.4e7 | - |
| aim-200-2_0-yes1-3 | literal | TIMEOUT at 2e9 | 13.3M | 2e9 | 11.1s |
| aim-200-2_0-yes1-3 | focus | TIMEOUT at 5e8 | 4.5M | 5e8 | - |

Decisions ~= conflicts in every run: almost every decision dies at once, i.e. the tree is leaf-dominated. Random-order branching with unit propagation and the 3-hit rule is exponential on n=100/200 AIM.

### Conclusions
- Sound (0 invalid models, 0 wrong UNSAT/SAT verdicts over 144 probe runs + 72 CLI runs) and complete in principle; first goc variant that can PROVE UNSAT (5/24 here, all n=50 + 3 more at n=50 within budget).
- Not competitive with goc.3's 43/48 init-only on satisfiable instances (29/48), and it cannot finish n>=100 unsatisfiable ones within 5e7 visits.
- Old goc.4 (ladder/rogue ordering/fallback) is gone from src; its results remain in sections 12-13 for reference.
- Unit tests: 184,161 checks, 0 failures (goc.4 cases: SAT model, UNSAT refuted, tautology/duplicates/unit, contradictory units, 25 seeds).

## 15. goc.4 with restarts (random base + order redrawn, Luby/geometric/fixed slices)

Structures are built once; `g4_reset` redraws the base assignment and `g4_run` the variable order. Total work budget fixed at 5e7 clause visits per instance; probe = tools/goc4_probe.c (args: budget seed slice0 grow; grow = 0 means Luby, 1 = fixed slice). Solved counts of the 48 satisfiable instances, per seed; UNSAT proofs of the 24 unsatisfiable instances (seed 1 only).

| schedule | SAT per seed | mean SAT | UNSAT proven | complete? |
|---|---|--:|--:|---|
| no restarts | 25, 25, 27, 24 | 25.3 | 6 | yes |
| geometric x2 from 1e5 | 25, 27 | 26.0 | - | yes |
| geometric x2 from 1e6 | 25, 31, 24, 25 | 26.3 | - | yes |
| geometric x2 from 5e6 | 26, 28 | 27.0 | - | yes |
| geometric x1.5 from 1e6 | 26, 29 | 27.5 | - | yes |
| geometric x1.3 from 3e5 | 27, 27 | 27.0 | - | yes |
| geometric x1.1 from 3e5 | 27, 25, 29, 29 | 27.5 | - | yes |
| geometric x1.1 from 1e4 | 26, 28, 24 | 26.0 | 7 | yes |
| geometric x1.2 from 1e4 | 27, 26, 31 | 28.0 | 5 | yes |
| fixed 1e6 | 28, 27 | 27.5 | - | no |
| fixed 3e5 | 30, 29, 29, 29 | 29.3 | - | no |
| fixed 1e5 | 31, 33, 32, 32 | 32.0 | - | no |
| fixed 5e4 | 34, 33, 32 | 33.0 | - | no |
| fixed 3e4 | 35, 32, 34 | 33.7 | - | no |
| fixed 1e4 | 33, 34, 35 | 34.0 | 3 | no |
| **Luby, unit 1e4 (default)** | 32, 30, 33 | **31.7** | **6** | yes |
| Luby, unit 3e4 | 30, 30, 29 | 29.7 | 6 | yes |

Seed noise is about +-2 solves, so differences under ~2 are not meaningful. Heavy-tailed cost: many short runs beat one long run (fixed slices 1e4-5e4 plateau at 33-34), but a fixed slice cannot refute a tree bigger than itself (UNSAT proofs fall from 6 to 3). Luby keeps the short runs and unbounded growth, so it keeps all 6 proofs.
Luby sequence verified: 1 1 2 1 1 2 4 1 1 2 1 1 2 4 8 1 1 2 1 1 2 4 1 1 2 1 1 2 4 8 16.

### End-to-end, shipped default (Luby, unit 1e4, total 5e7 visits), `--init goc.4 --steps 0 --restarts 0`, default seed, SAT verified independently

| set | SAT | UNSAT proven | UNKNOWN | invalid | wrong verdicts |
|---|--:|--:|--:|--:|--:|
| 48 satisfiable | 31 | 0 | 17 | 0 | 0 |
| 24 unsatisfiable | 0 | 6 | 18 | - | 0 |

By size: n=50 sat 16/16, n=50 unsat 6 proven of 8; n=100 sat 12/16, unsat 0/8; n=200 sat 3/16, unsat 0/8. (Without restarts: n=100 sat 9/16, n=200 sat 4/16, 29 SAT and 5 UNSAT in total.) Total 14.2s for 72 runs, worst 0.69s. Unit suite: 184,161 checks, 0 failures. Memory flat (8 MB peak at 13M decisions).
Still below goc.3's 43/48 init-only on satisfiable instances; n=200 remains out of reach for random-order branching.
