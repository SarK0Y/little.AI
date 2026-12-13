# Kaa

Kaa is Chessy's atom knowledge directory. The minimal bootstrap rules live in
`seed.rules`; Chessy loads them at startup rather than defining them in C.
The prior hand-written set is retained in `legacy.rules` for comparison. Set
`KAA_RULES` to load a different rule file. Each non-comment line contains a
module name followed by one CoEn rule clause, with at most three literals:

```text
CORE -MATE STRONG
OPENING -DEVELOP -e:HANG GOOD
```

`seed.rules` contains only the initial survival/tactical instincts. It is not
yet a learned rule set. `prefix_trial.py` can crystallize trial observations
into unit-CNF atoms with `--crystallize` (default:
`kaa/prefix-atoms.cnf`). Use `--extend-prefix` with `--frontier` to append the
first lexicographic continuation when every candidate at the current frontier
is empirically draw-stable; `--max-prefix-plies` limits growth. An observed
draw remains evidence about the opponent and side tested, not a general claim
about the position.
