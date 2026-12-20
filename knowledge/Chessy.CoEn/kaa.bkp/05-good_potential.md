# Kaa input atom catalogue

Every atom in the engine's `N_INPUT` registry is an editable observation in
all five files under `kaa/instincts/`. Names are matched case-insensitively.
Prefix an atom with `!` to require it to be false; combine conditions with
`/\\`. These are candidate-move observations: each value is evaluated after
the candidate move has been made.

This file documents the implementation currently present in `chessy.c`.
It does not redefine the detector formulas. If a formula changes in C, update
this reference and its tests together.

## Tactical and material atoms

| Atom | Current meaning |
|---|---|
| `MATE` | The candidate leaves the opponent with no legal move while in check. |
| `STALE` | The candidate leaves the opponent with no legal move and not in check. |
| `CHECK` | The candidate gives check. |
| `WINS` | Immediate static-exchange net material is positive (`gain - opponent's best capture threat > 0`). |
| `LOSES` | Immediate static-exchange net material is negative. |
| `HANG` | The opponent has a legal capture whose estimated net gain is positive. |
| `TRADE` | The candidate captures and the immediate static-exchange net is zero. |
| `FATAL` | The optional fatal-move checker finds at least one fatal opponent reply; enabled with `CHESSY_FATAL=1`. |
| `fair_exchange` | A capture where mover and victim are the same piece class; bishop and knight are treated as interchangeable. |
| `AL` | `fair_exchange OR No_moves_left`, subject to the existing atom-enable dependencies. When AL is true and AP is false, capturing an enemy heavy piece (queen, rook, bishop, or knight) earlier in the accepted exchange line earns an urgency bonus in the candidate key. |
| `attack` | `(good_potential OR No_moves_left OR MATE) AND (AL OR No_moves_left OR MATE)`, subject to atom-enable dependencies. |
| `good_potential` | After the move, the mover has at least as many attacking pieces on the destination square as the opponent: `count_att(after, to, mover) >= count_att(after, to, opponent)`. |

## Positional and move-shape atoms

| Atom | Current meaning |
|---|---|
| `DEVELOP` | A knight or bishop moves from its original back rank. |
| `CENTER` | The destination is one of the four central squares. |
| `CASTLE` | The move is a king move by two squares (ordinary castling detector). |
| `KINGACT` | A king move that reduces the king's distance to the board centre. |
| `PUSH` | A non-capturing pawn move. |
| `REPEAT` | The resulting position hash already occurs in the supplied game history. |
| `CTRSTEP` | A knight, bishop, rook, or queen moves to a square with a lower precomputed centre-step distance. |
| `queen_w` | The candidate move is made by White's queen. |
| `queen_b` | The candidate move is made by Black's queen. |
| `PROTECT` | The number of friendly protected pieces increases after the move. |
| `LOOSE` | The number of friendly loose pieces increases after the move. |
| `blockade` | The destination is the single-push square of an enemy pawn that was free to advance (the square was empty before the move); the move stops that pawn. |
| `clearance` | A non-promoting pawn move after which the mover's rooks, bishops, and queen see more squares along their rays than before (lines opened for the heavy pieces). |

## Pressure and derived tactical signals

| Atom | Current meaning |
|---|---|
| `AP` | Assault Potential is positive after the candidate move. |
| `PKT` | The AP detector identifies a knight threat against a friendly non-king piece. |
| `IC` | Incremental Choking is positive: the opponent's safe distinct legal destinations are reduced. |
| `_castle` | Composite signal: `AP OR IC OR PKT` (respecting the corresponding atom-enable flags). This is distinct from `CASTLE`. |
| `No_moves_left` | The opponent has zero legal replies after the candidate move (mate or stalemate). |
| `Move_king` | Composite signal: `No_moves_left OR _castle` (respecting atom-enable dependencies). Despite the historical name, it is not simply a test that the moved piece is a king. |

## Memory and learned statistics

| Atom | Current meaning |
|---|---|
| `MEMGOOD` | Position memory has enough samples and mover score is at least 75%. |
| `MEMBAD` | Position memory has enough samples and mover score is at most 25%. |
| `PSGOOD` | Piece/support/phase statistics have enough samples and score is above the configured positive margin. |
| `PSBAD` | Piece/support/phase statistics have enough samples and score is below the configured negative margin. |
| `KEEPLOW` | The moved piece's learned keep rate is below the configured threshold in its attacked/support bucket. |

## Book and ranking observations

| Atom | Current meaning |
|---|---|
| `PREFIX` | Candidate matches the stable move in the global opening book. |
| `EXACT_PREFIX` | Candidate matches the opponent-specific saved prefix move for the current ply, if legal. |
| `POCMAX` | Candidate is within 3% of the maximum Poc value among legal candidates. |

## Parameterized ply predicates

These are parsed directly by the instinct expression loader, not part of the
fixed input-atom bitset:

- `ply<N>` — current position's zero-based ply equals `N`.
- `ply_more<N>` — current ply is strictly greater than `N`.
- `ply_less<N>` — current ply is strictly less than `N`.

The initial White-to-move position is ply 0; after White's first move it is
ply 1. Use complementary comparisons rather than negating a parameterized
ply predicate. Contradictory ply constraints are rejected when the instinct
files are loaded.

## Not editable as instinct observations

`STRONG`, `GOOD`, `BAD`, `FORBID`, and `NOGO` are derived CoEn outputs, not
candidate input observations. They are therefore intentionally rejected by
the instinct parser. Instinct files choose among observations; they do not
rewrite the CNF outputs or the detector formulas.
