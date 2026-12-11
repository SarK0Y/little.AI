# Chessy.CoEn

First CoEn application: a chess engine in C whose move choice is a context query (see `../CoEn/drafts` and `CoEn.1.md`).

| File | Role |
|---|---|
| `chess.c/.h` | board, legal movegen, castling/ep/promotion, FEN, perft (verified on 5 standard positions) |
| `coen.c/.h` | CoEn core: atoms with `v`/`e`, rule atoms grouped in modules, LCM L1 (on/off), L2 (polarity flip), L3 (emptiness setting), compile to 3-CNF, built-in DPLL |
| `chessy.c` | detectors (seed reflexes), seed rules, context selector, move choice, UCI loop |

## How a move is chosen
1. **Detectors** observe each legal move: MATE, STALE, CHECK, WINS/LOSES (static exchange), HANG, TRADE, DEVELOP, CENTER, CASTLE, KINGACT, PUSH, REPEAT. Each atom is *triggered* (`v`) or *silent* (`e`); silence is used as information (`-e:HANG` = "nothing hangs").
2. **Seed rules** (3-CNF) derive the output atoms STRONG / GOOD / BAD / FORBID.
3. **Context (LCM)** from phase and material switches rule modules (opening / middlegame / endgame, draw-avoid vs draw-seek, trades) and flips the polarity of TRADE when behind.
4. Per move the masked CNF plus observations is compiled and DPLL asks which outputs are *forced*. Ranking: tier, then net material, then a small positional term.

## Use
    make test                 # perft suite + 20 games vs a random mover
    ./chessy                  # UCI (cutechess-cli, Arena, ...)
    ./chessy explain [fen]    # context, modules, and every move with its atoms and forced outputs
    ./chessy bestmove [fen]
    ./chessy vsrandom N

## Limits (honest)
No search: one ply plus a static threat check. It never gives away a piece to a one-move capture it can see, takes mates in one and free material, but will lose to any engine that looks two moves ahead. Masks are fixed per query (context chosen in C); free mask bits, nested atoms, maybe atoms with counted `P`, and emptied clauses as objects are not implemented yet.
