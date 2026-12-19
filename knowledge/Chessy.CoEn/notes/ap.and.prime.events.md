# AP, PKT, IC and the prime events — code against the notes

Merged reading of `notes/major.changes.md`, `notes/core.rules.0.md`,
`notes/very.root.of.chess .md` and the audit findings
(`chessy-audit/AP_FINDINGS.md`, `WEAK_SPOTS.md`).

## 1. The rank order and the code

`major.changes.md` gives the paradigm:

1. Mate or check.
2. Prefix or exact_prefix.
3. AP or PKT.
4. IC.

`candidate_better()` (chessy.c:1453) today puts the prefix ranks **first**,
before the mate check:

    R_EXACT_PREFIX -> R_PREFIX -> MATE -> f[0] (STRONG) -> ...
    -> instinct_rank (PKT/AP/IC/atoms) -> key

So the order in code is **2, 1, 3, 4**, not 1, 2, 3, 4. A book move outranks a
mate in one. That matches the README (prefix is the saved line and is played
"regardless"), but not `major.changes.md`. Pick one: either the book is a
training convenience that should never outrank a proven mate, or the note is
wrong.

The rest of the order holds: MATE/STRONG is compared before instinct ranks, so
AP/PKT/IC only decide between moves of the same tier. The AP instinct does not
"override" a mate in the tier logic — what it does is win the tie **inside the
STRONG tier** when a mate has no MATE atom (the stalemate-shaped mates in the
audit), and it wins the neutral tier almost everywhere (see §3).

## 2. "AP, PKT & IC must be set via checkers of fast attacks"

This is the note's own statement of the intent, and it is the one thing the
code does **not** do.

* `assault_potential()` (966) is `fast_choke_points(us) - fast_choke_points(us^1)`.
  `fast_choke_points` is `Σ popcount(geometric & ~actual)` per N/B/R/Q — a
  **blocked-destination count**, i.e. cramp. It is not an attack at all.
* `very.root.of.chess .md` says the same thing from the other side: "Fast
  offensives can be estimated as if there're no choke points at all, then just
  count CPs" and "player must maximize choke points for an opponent & minimize
  for oneself". So the author's AP **is** the choke balance — and the README's
  §AP (attackers per friendly square, 1/distance to king, PKT ×80,000,000) is a
  different, newer description that was never coded.
* The only "fast attack checker" in the tree is `knight_attacks_to()` (957),
  and its result is thrown away: `pkt` is a boolean set by the first knight
  that attacks any of our non-king pieces (972), then `break`.
* `defend_mask()` (861) is the friendly protection graph (who defends us), used
  by the mutual-support metric — the opposite direction.

So: the notes and the code agree that AP is the choke balance; the README
disagrees with both. The "checkers of fast attacks" requirement is unmet for
AP, PKT and IC alike. IC (`hold_area`) is a mobility-area delta, also not an
attack count.

## 3. What the choke balance does on a real board

`fast_choke_points` measured on the standard positions:

| FEN | white | black | AP (white) |
|---|---|---|---|
| `r1bqkbnr/pppp1ppp/2n5/4p3/2B1P3/5N2/PPPP1PPP/RNBQK2R w` | 43 | 39 | +4 |
| `r1bq1rk1/pp2ppbp/2np1np1/2p5/4P3/2PP1NP1/PP1N1PBP/R1BQ1RK1 w` | 43 | 39 | +4 |
| `6k1/5ppp/8/8/8/8/5PPP/4R1K1 w` | 17 | 5 | +12 |

Per candidate in the second position the AP moves by 1–2 (a single blocked
square on one piece): `a1b1 +4`, `d1e2 +5`, `d1b3 -1`, `d1a4 -2`, `d1e1 +6`.
With `CHESSY_AP=10` and `key -= ap * ap_cur / 10` that is a tie-breaker, and
`ap > 0` is true on 22 of 28 legal moves — so the **atom** that feeds the AP
instinct is true almost everywhere. The instinct `!pkt /\ !prefix /\ !ap`
therefore fires on nearly every quiet move. That is the real reason it looked
like it "overrode" mates: it was not overriding the tier, it was the only
candidate in the tier that had a rank at all.

The sign is also inverted relative to the notes: the note says *maximize choke
points for the opponent*, the code computes `own - opp` and then subtracts it
(`key -= ap`), which does penalise having more choke points than the opponent —
that part is consistent. What is missing is the second half of the note:
*"Blocking is more preferable than killing"* has no term anywhere; the ranking
rewards captures (`gain*1000`) far more than a block.

## 4. PKT: the ×80,000,000 is not there

`core.rules.0.md` §3: *"PKT - for a non-king square, set AP = AP × 80,000,000.
If a direct threat to the king is going on, set AP = 0 instead."*

Code: `pkt` is a boolean, no multiplication, and no suppression when the king
is in check (the suppression the note describes is absent). PKT enters the key
only through `c->key -= c->ev.ap * ap_cur / 10` when `obs[A_PKT]` — the same
term as AP, no factor.

## 5. Good tempo: absent

`major.changes.md` remark 2: *"player lost tempo if one piece makes at least
two moves in a row w/o strong attack (strong attack is a check w/ accepted
losses), but preferable behavior is: move any piece as less as possible."*

There is no `good_tempo` atom, no per-piece move counter across plies, and no
"same piece twice" penalty in `evaluate_moves`. `hist` is only used for
repetition hashing. This is a clean, self-contained atom to add: it needs the
last move's from-square (available from `hist`/game state) and the current
candidate's from-square.

## 6. What to do, in the order the notes imply

1. **Decide the rank order** (mate vs prefix). If `major.changes.md` wins, move
   the two prefix checks below the MATE check in `candidate_better()` and in
   `choose()`'s early returns. One-line change, testable with the probe suite.
2. **Implement `attackers_to(p, sq, by)`** (~10 lines, bitboards already exist:
   pawn diagonals, knight table, `DDF/DDR` sliders). Then:
   * PKT = "a non-king square of ours is attacked by a knight" → set
     `ap *= 80000000` for that square, and `ap = 0` when our king is in check
     (the note's suppression).
   * AP = king-zone pressure difference, so the name matches the number.
   * Keep `fast_choke_points` as a separate named term (`cramp`), not AP.
3. **Add the block-over-capture preference**: a block of a heavy's ray is worth
   more than the capture of a pawn; the note says blocking is preferable
   because you cannot capture your own pawn. The `heavy_target_score` already
   ranks targets by blocked destinations — extend it to reward *increasing* the
   opponent's choke count on the square in front of their heavies.
4. **Add `good_tempo`**: two consecutive moves by the same piece without a
   check that accepts the loss → BAD (or a key penalty), default on in the
   opening/middlegame modules.
5. Re-measure with `probe`/`fuzz` and the `duel` harness; the audit's mate-guard
   patch already gives 6/6 mates in one as the baseline to keep.

## 7. Open question for the notes

`major.changes.md` lists "Mate or check" as prime event 1 — but *check* is not
a decision, it is a feature of a move. In the current ranking CHECK is an atom
that only contributes to `attack`; it has no rank of its own. If check is meant
to be a prime event, it needs a rank between mate and prefix, and the
"check with accepted losses" clause from remark 2 is the condition.
