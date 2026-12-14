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

The prioritized instincts are in `instincts/`, one file per instinct. Chessy
loads and evaluates these conjunctions for every candidate move. A stable book
move wins first; otherwise Chessy favors avoiding PKT, then AP, then uses IC
when neither risk signal fires. `IC` (Incremental Choking) is currently
measured as the reduction in distinct legal opponent destinations that are not
left immediately capturable without a defender. Existing strong-move and
NOGO safeguards remain in force.

`seed.rules` contains only the initial survival/tactical instincts. It is not
yet a learned rule set. `prefix_trial.py` can crystallize trial observations
into unit-CNF atoms with `--crystallize` (default:
`kaa/prefix-atoms.cnf`). Use `--extend-prefix` with `--frontier` to append the
first lexicographic continuation when every candidate at the current frontier
is empirically draw-stable; `--max-prefix-plies` limits growth. An observed
draw remains evidence about the opponent and side tested, not a general claim
about the position.
