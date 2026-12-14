# Acidic GOC (src/acidic.goc.c)

goc.3 + acid.3's dissolver: every variant goes closure -> dissolve (unit propagation +
resolution (x v A)(-x v A) => A, parents killed) -> closure, to a fixpoint. acid.3's "maybe"
stack (fix var, try value and flip, re-derive, dissolve) is what goc's 2^m enumeration of
the top-m variables already does each round, so no separate maybe stack / votes.

Result on AIM (init-only, details in playground/goc.3.md section 10): sound (0 wrongful
kills over 13,056 variants) but weak. Dissolver kills ~3% of variants closure leaves alive and
forces extra literals in ~5-11% of survivors. No SAT gain over goc.3 at m=4 (30 vs 30), +1 at
m=2, 12-25x slower, and none of goc.3's 5 residual m=8 failures solved. Reduced-formula
ordering (-DAG_REDUCED_ORDER=1) is worse (15 vs 24 at m=2, 26 vs 30 at m=4) and is off.
Raising m on goc.3 is the better lever (m=10 solved 3 of those 5 in < 5s).
