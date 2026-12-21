# Game autopsy: 1. e3 d5 2. Bb5+ Nd7 … Qxg2# (Chessy white, lost)

Date: 2026-12-21
Flags under test: `CHESSY_SMALL=32 CHESSY_POLICY=bf CHESSY_THREAT=1 --piece-economy --pe-depth 8 --pe-repeat-cost 32 --atom-on good_potential`

## Verdict: the switcher works

Every one of Chessy's 18 white moves in the recording reproduces **exactly** from the
current source with these flags (verified by replaying the game move-by-move through
`why`/UCI). There is no old-logic leak: e.g. 13.Nf4 (h3f4), 14.exf4 (e3f4), 17.cxd3,
19.Kg3 all come from the bf policy + instincts of the *new* logic. The black moves in
the PGN are the opponent's, not Chessy's.

(Reproduction required the correct UCI list — SAN conversion pitfalls: 6…Ne7 = g8e7,
7…Nf6 = d7f6, 8…Bxh3 = c8h3, 13.Nf4 = h3f4, 18…Ng4+ = f6g4.)

## How the game was actually lost (two Chessy decisions)

### Ply 13, 7.Qh3 — LOOSE instinct over a 3-move workable set
After 6…Ne7 only 3 of 39 moves are non-NOGO (Qh5/Qd3/Qh3). The node-budgeted search
dies at depth 3 (6000-node budget exhausted) scoring all three badly:
Qh5 −310, Qd3 −344, **Qh3 −278** — so Qh3 was, at that truncated depth, the least bad.
The LOOSE instinct ranked it first. Defensible given the information, but the queen
now sits on the c8–h3 diagonal, currently blocked by the d7-knight.

### Ply 15, 8.Bd3 — the real bug: all-NOGO fallback ignores material
7…Nf6 opens the c8–h3 diagonal; the queen on h3 hangs. The engine *knows*:

```
workable set: 35 legal moves, 0 not NOGO
active atoms: LOSES HANG …   net −570
```

With every move NOGO, `choose()` runs **no search** ("tier ranking") and falls back to
`candidate_better` ordering — which compares `instinct_rank` *before* material. The AP
instinct (h7d3) therefore beats neutral queen retreats. The ranking table shows the
engine had near-free rescues on the board:

```
h7d3  -1  -570   <- played
h3h4  -1   -10
g2g4  -1   -10
h3f3  -1  -330
```

**Fix (one point):** when no candidate is non-NOGO, the fallback must minimise
`ev.net`/`ev.loss` (the CoEn `key` already encodes net*1000) instead of letting
`instinct_rank` decide. Smallest change: in `candidate_better`, compare `x->ev.net`
before `instinct_rank` when both candidates are tier < 0 (all-NOGO case). Alternatively
in `choose()`, when `nw == 0`, re-rank the whole legal set by key before returning.

## Secondary findings

1. **bf depth is effectively 2–3 ply.** With `--piece-economy` the leaf runs
   full-window qsearch (depth 4) + piece-economy eval; the default 6000-node budget
   (`CHESSY_NODES`) is exhausted mid-depth-3 in nearly every position ("keeping the
   result of depth 2"). Raising the budget or trimming the PE leaf cost would let bf
   actually see the 5.Bxh7/7.Qh3-class tactics.
2. **mate_threat_checker is uncapped:** 150–250k nodes per `why`/bestmove (depth-4
   full-width over four heavies per candidate). It dominates runtime; it does not
   respect CHESSY_NODES.
3. **Silent illegal-move skip in UCI mode:** `uci_loop` ignores `game_move`'s return;
   a rejected token in `position … moves` is skipped and play continues on a corrupted
   board with no diagnostic. During this investigation a mis-transcribed move list made
   the engine freeze several plies behind with no stderr output. Add
   `fprintf(stderr, "chessy: skipping illegal UCI move '%s' at ply %d\n", …)`.

## Reproduction data

- Correct UCI: `e2e3 d7d5 f1b5 b8d7 d1h5 c7c6 b5d3 e7e5 d3h7 f8d6 h5f5 g8e7 f5h3 d7f6 h7d3 c8h3 g1h3 d8d7 f2f3 e5e4 f3e4 d5e4 d3c4 e7f5 h3f4 d6f4 e3f4 f5h4 e1f1 d7g4 d2d4 e4d3 c2d3 g4d1 f1f2 f6g4 f2g3 d1h1 b1c3 h1g2`
- Key positions: ply 15 FEN `r1bqk2r/pp2nppB/2pb1n2/3pp3/8/4P2Q/PPPP1PPP/RNB1K1NR w KQkq - 5 8`
- Scratch binaries used for traces: `/tmp/ch/chessy`, `/tmp/ch/leg` (glibc-2.34 vs local 2.31 — the shipped `./chessy` cannot run in this VM; rebuilt from identical source).
