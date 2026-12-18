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

Chessy loads two layers of editable instincts from `instincts/`:

- The five strategic slots (`00-exact-prefix.md` through `04-ic.md`) retain
their original precedence and special behavior. In particular, EXACT_PREFIX
and PREFIX can directly select their legal recorded move.
- `instincts/atoms/` contains one file for every registered input atom. Each
file is an independently editable conjunction and may use any input atom plus
the parameterized ply predicates. These atom-specific instincts are checked
when none of the five strategic slots matches. Their file order follows the
atom registry in `chessy.c`; earlier registry entries have higher priority.

Each file contains one expression inside a Markdown code fence. Names are
case-insensitive; `!atom` means the atom must be false, and `/\` joins
conditions with AND. For example:

```text
attack /\ good_potential /\ !no_moves_left /\ ply_more<12>
```

All 39 registered input atoms have their own default file in
`instincts/atoms/`, initially containing that atom as its expression. Edit a
file to add conditions, negate observations, or add ply restrictions. The
five strategic files remain separate and may also use any input atom. The
authoritative catalogue, including detector semantics and composite
 dependencies, is in [`05-good_potential.md`](05-good_potential.md). The five
derived output atoms (`STRONG`, `GOOD`, `BAD`, `FORBID`, `NOGO`) are not
candidate observations and cannot be used in instinct expressions.

The `queen_w` and `queen_b` atom files are dormant by default (`queen_w /\ ply_less<0>` and `queen_b /\ ply_less<0>`), so adding the observations does not automatically promote queen moves. Use these atoms in any instinct expression, or edit their own files to define a deliberate color-specific queen policy.

Early queen policy: the queen's long reach dominates the geometric metrics (IC's hold-area delta, AP choke points), so before this policy quiet queen sorties outranked developing moves in the opening. The engine now handles this in two places, both switchable through the atoms' L1 masks:

- `04-ic.md` excludes queen moves (`!queen_w /\ !queen_b`), so the IC instinct never selects a queen move; PKT and AP are demotion reflexes and keep applying to queens.
- The candidate key demotes any opening-phase queen move that the rules do not already mark GOOD/STRONG, so materially winning queen captures and mates are unaffected. Masking `queen_w`/`queen_b` switches the guard off per color and restores the old behavior.

The legacy ranking order remains PKT, AP, neutral, IC. Atom-specific instincts
form an additional layer between neutral and IC; EXACT_PREFIX and PREFIX keep
their original top-level precedence and direct-move behavior. Within the
atom-specific layer, the first matching file in registry order wins. The
normal STRONG/NOGO/tier safeguards still precede instinct rank in candidate
comparison, and CoEn scoring still breaks ties within a rank.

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

The Lichess bot uses the configured prefix-store file (default
`kaa/opponent-prefixes.json`); the file itself identifies the opponent and
does not depend on Lichess exposing that opponent's ID. Each file stores
separate White and Black lines. Chessy follows the saved line for the color it
is playing. A loss replaces that color's line with the game's moves; wins and
draws leave the store unchanged. If that selected line has no move at a
position, the shared `chessy.book` is tried before normal instinct and rule
ranking.

## Assault Potential and choke points

AP is a geometric choke-point balance. Positive AP is a liability for the
side being evaluated: count that side's blocked routes, then subtract the
opponent's blocked routes. Chessy therefore prefers moves that create more
choke points for the opponent and fewer for itself.

- Fast choke points cover bishops, knights, rooks and queens. Their geometric
  reach is computed without occupancy restrictions; occupancy-aware reach is
  computed separately. Missing squares behind blockers are choke points.
  Counts are per piece, so independent blocked routes are retained.
- Slow choke points cover king-and-pawn movement. They are counted only when
  the board contains exactly the two kings and pawns; they are zero in the
  opening and middlegame.
- Geometry uses 64-bit square bitmaps and population counts rather than
  searching move trees.
