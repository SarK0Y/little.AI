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

The four active instincts are in `instincts/`, one file per instinct. Chessy
loads and matches these conjunctions against each legal candidate's
observations; they guide ranking and are separate from CNF rules. These
conditions are mutually exclusive as written and map to the following ranks:

| File | Condition | Effect |
|---|---|---|
| `01-prefix.md` | `prefix` | A stable move in the opening book; when present, that move is played directly. |
| `02-pkt.md` | `!prefix /\ pkt` | Assigns the PKT rank when a friendly non-king piece is under knight threat. |
| `03-ap.md` | `!pkt /\ !prefix /\ ap` | Assigns the AP rank when other assault pressure is detected. |
| `04-ic.md` | `!prefix /\ !pkt /\ !ap /\ ic` | Assigns the IC rank when neither risk signal applies and the opponent's safe legal destinations are reduced. |

For non-book choices, candidate ordering prioritizes STRONG, then non-NOGO
moves, then non-negative tiers. It next orders instincts PKT, AP, neutral, IC;
the CoEn score breaks ties within each rank, and IC ties prefer the larger
reduction. PKT/AP observations also affect CNF outputs and AP scoring, so an
instinct rank is only one part of the decision, not a standalone reward for a
safer move. `IC` (Incremental Choking) is measured as the change in distinct
legal opponent destinations that are not left immediately capturable without
a defender. AP/PKT detection and scoring are enabled by default;
`CHESSY_AP=0` disables them. `--atom-off` can mask instinct atoms.

Selecting `KAA_RULES=kaa/legacy.rules` changes the CNF rule file only; it does
not turn these instincts off. Conversely, editing or crystallizing observations
does not create new active instincts or automatically add rules to the loaded
CNF.

`seed.rules` contains only the initial survival/tactical CNF rules. It is not
yet a learned rule set. The separate `chessy.book` supplies the `prefix`
observation; the prefix trial runner does not update that book. It can
crystallize trial outcomes into a separate unit-CNF file with `--crystallize`
(default: `kaa/prefix-atoms.cnf`). Use `--extend-prefix` with `--frontier` to
append the first lexicographic continuation when every candidate at the current
frontier is empirically draw-stable; `--max-prefix-plies` limits growth. An
observed draw remains evidence about the opponent and side tested, not a
general claim about the position. The generated CNF is not automatically
loaded by Chessy.

The Lichess bot records the longest completed line in the configured
prefix-store file (default `kaa/opponent-prefixes.json`). The file itself
identifies the opponent; it stores separate White and Black lines and does not
depend on Lichess exposing that opponent's ID. On a matching position, that
line takes precedence over the shared `chessy.book`; if it has no move there,
the shared book is tried before normal instinct and rule ranking. A longer
completed game replaces the saved line for that color; a shorter or equal-length
game leaves it unchanged.
