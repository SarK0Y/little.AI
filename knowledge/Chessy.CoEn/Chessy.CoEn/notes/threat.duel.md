# mate_threat_checker: A/B duel measurement (2026-12-18)

Head-to-head duel, same policy (bf) both sides, side A carries CHESSY_THREAT=1.
500 games per arm (5 seeds x 100 games, colors alternate, 300-ply cap).

## Results

| arm    | W(=A wins) | D   | L   | side-A score | decisive win rate |
|--------|-----------|-----|-----|--------------|-------------------|
| plain  | 77        | 303 | 120 | 45.7%        | 39.1% (77/197)    |
| THREAT | 93        | 307 | 100 | 49.3%        | 48.2% (93/193)    |

Per-seed score diffs (threat - plain): +4.5, +0.5, +10.5, +6.0, -3.5
-> paired mean +3.6%, t=1.51.
Decisive-game comparison: z = 1.81 (p ~ 0.07, two-sided).

Verdict: consistent positive trend (4 of 5 seeds), not statistically
significant at 500 games. Costs ~6x wall time per game (h2 searches).
Note: side A scores below 50% in both arms even with alternating colors —
the duel harness gives side A quirks (narrow term) that handicap it; the
cross-arm comparison is the meaningful one.

## Childish-mate game check (14-move Qxf8#)

At the position before 12...f6 (after 12.Nxg5), the engine does NOT
reproduce the game's blunder: it plays Qxg5 (WINS atom, +320), and
mate_threat_checker confirms no forced mate by the two heavies within
4 plies (51184 nodes).

At the position after 10.Qc4+ (before 10...Ke7), no forced mate is visible:
the actual mate is ~7 plies away, outside the THREAT_DEPTH 4 window by
design. The checker protects exactly what it claims, no more.

## Geometric pruning of the restricted search (same day)

The defender side of the restricted search is no longer full width. A
defensive reply is evaluated only if it moves the king, captures a tracked
piece, checks the attacker's king, or touches the influence squares (king
zone + tracked-piece geometric reach + rays of enemy pieces already aiming
at the zone); all remaining replies provably share one value and a single
representative is evaluated. On the attacker's final ply only checking
moves are tried (a non-checking move can never mate; all non-mating
replies score exactly 0).

Differential test: full-width reference vs pruned search over 1500 game
positions (explain output, including every candidate's mate_threat atom) --
bit-for-bit identical. One real bug was found and fixed on the way: the
first version skipped irrelevant replies entirely and missed that a
"pass" reply (e.g. a pawn push that keeps the king where the mating
attempt fails) can be the defender's only saving move; hence the
single-representative rule.

Measured on 300 positions: nodes 331266 -> 35642 (0.108x), checker wall
time per duel game roughly 4x faster (20-game CHESSY_THREAT duel 53s ->
13.5s, plain bf duel 8.6s).
