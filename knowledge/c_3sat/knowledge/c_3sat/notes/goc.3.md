# GOC.3

Diagnosis (tools/goc_trace.c, exact DPLL after each adoption): every plain-GOC failure on
AIM `yes1` originates in round 1. Exactly one round-1 variant is consistent with the unique
solution, and it is never the longest chain.

`goc.3` fix: round 1 keeps every non-dead chain and tries them longest-first, continuing
each with plain GOC (rounds 2+) until one ends SAT. If none does, the output equals plain
GOC's. Round 1 stores only (combo, chain length); chains are re-derived when tried.

AIM, init-only, m=2/4/8 SAT of 48: goc 14/23/30, goc.2 18/24/31, goc.3 24/30/43.

Known limit: the same "longest != correct" flaw recurs at round 2+. All 5 residual m=8
failures reach the correct round-1 chain and go wrong in round 2. Next step: apply the
same try-all-chains backtracking at every round (DFS).
