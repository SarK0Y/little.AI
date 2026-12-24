# Chessy forest

`forest.py` learns fixed-length prefixes from recorded games using the same
Piece Economy paradigm as BF. Every recorded move is scored with a full-width
worst-case reply search (`--pe-depth`, default 4 plies including the played
move), with repeated-piece move costs (`--pe-repeat-cost`, default 32 cp).
King safety is a hard gate for loss-derived candidates. It stores the
human-readable JSON forest and emits `prefixes/stable.tsv`, a compact
runtime index consumed directly by the C engine.

## Build and inspect

```sh
python3 forest.py learn ./games --length 16 --pe-depth 4 --pe-repeat-cost 32
python3 forest.py show
```

Stable entries and promising win/draw entries are exported to the runtime
index. Candidate loss-derived prefixes are never used during live play.

## Opponent wins and draws

Every game Chessy did not win contributes a perhaps prefix whose length equals
the length of the game it was recorded from — the whole line, not the fixed
`--length` slice used for loss-derived stable candidates.  The engine follows
a line only while its length still reaches the length of the new game plus
the 2nd moment (2 plies): once the new game has played so many plies that the
line cannot supply the move and the reply, the line is exhausted and the
original piece-economy behavior takes over.  A loss is recorded
for the side that won it (the opponent's winning line); a draw is recorded for
both sides. A Chessy win is not recorded: a game we can already win has nothing
to teach. Legacy untagged records are assumed to be losses, so their winner is
recorded. This is a separate archive from the stable JSON, but its entries are
exported into `stable.tsv` under the `perhaps_won` and `perhaps_draw` source
tags.

Games are stored exactly as they were played: no replay, no diagnosis, no
quality ranking. Wins and draws are separate tiers, so a draw cannot erase a
win and a win does not erase the draw alternative. Re-adding an identical
side/result/move line only raises its observation count; different move
sequences remain separate alternatives.

## Live use

The C engine loads `forest/prefixes/stable.tsv` at startup only when its header
contains `paradigm=tempo_pe_v1`. Legacy indexes are ignored, so old-logic
prefixes cannot silently take over the new evaluator. For every tagged
line it replays the UCI moves from the initial position and indexes the next
move at every position where the stored `side` is to move. Lookup uses
Chessy's position hash, including side-to-move, castling rights and en-passant
state. Thus a branch can be consulted again after a transposition, not only at
the original absolute ply.

```sh
# Normal UCI engine; forest is enabled automatically when the index exists
./chessy

# Inspect the decision path
./chessy why

# Disable forest and use the ordinary instincts/evaluator
CHESSY_FOREST=none ./chessy

# Load a different runtime index
CHESSY_FOREST=/path/to/stable.tsv ./chessy
```

The forest is a preference layer, not a forced opening book:

- an explicit `EXACT_PREFIX` continuation retains its existing priority;
- mate, NOGO and soft-bad safeguards are checked before forest preference;
- among safe legal moves, the exact source order is `stable_won` >
  `stable_draw` > `perhaps_won` > `perhaps_draw`;
- within one source tier, confidence ranks matching branches, followed by
  Chessy's ordinary instinct/evaluation ordering;
- if no prefix source matches, the existing instincts are unchanged.

The UCI `info string Chessy ...` line includes the source, for example
`forest=stable-won confidence=N`. `why` also prints the chosen prefix source
and its confidence.

`CHESSY_FOREST` is a file path, not a directory. An absent default index is
silently treated as an empty forest, preserving memoryless/fallback behavior.

#### Piece-economy opening guidance (direct perhaps consumption)

Independently of the runtime index above, `--piece-economy` makes the engine
follow a `forest/perhaps/prefixes.json` line from the start of the game:
the prefix with the fewest moves per piece is chosen, won-side prefixes
outrank draw prefixes, and when no prefix covers the position the original
piece-economy search applies. Each perhaps prefix keeps the full length of
the game it was learned from, so a line can guide a whole game. See the
Chessy `README.md` section "Piece-economy opening guidance" for the exact
order, the `CHESSY_PERHAPS=<file|none>` override, and the rule that a prefix
providing an illegal move falls back to the original piece-economy behavior.
This reads the perhaps archive directly and is unaffected by `CHESSY_FOREST`.


#### Live Lichess feedback loop

`lichess_bot.py` finalizes each completed game using the Lichess game-state result,
then runs `forest.py add <record>`: the game is appended to
`forest/perhaps/prefixes.json` as-is and `prefixes/stable.tsv` is rewritten from
the existing stable JSON plus the perhaps entries. Nothing else is learned from
the game — no replay, no diagnosis — so `forest.py learn` stays a manual step for
the loss-derived stable prefixes. The bot serializes concurrent appends. The C
engine loads the absolute index path at startup, so a prefix added after a game is
used by the next game, not retroactively by the engine process that just finished.

```sh
python3 forest.py add ./games/game-id.game          # one finished game, as-is
python3 forest.py add ./games.pgn --chessy-name ChessyBot   # PGN games, via pgn-extract
```

`.pgn` inputs go through `pgn-extract -Wuci` (built from `forest/pgn-extract-17-21/`,
override with `PGN_EXTRACT=<path>`), which validates the move text and writes UCI
moves. A game whose `White` or `Black` tag equals `--chessy-name` (default
`chessy`, case-insensitive) is treated like a tagged `.game` record: a loss is
kept as the opponent's win, a draw for both sides, a Chessy win is dropped.
Untagged games are legacy records (the winner's line is kept); unfinished games
(`*`) are skipped, as are games with a FEN setup (lines are replayed from the
initial position). Re-importing the same file only raises observation counts.

The checked-in archive was formed from the 15,000 longest games of the Scid
`Engines.db` engine-vs-engine database (425–721 plies, selected from the `.si4`
index's ply counts): 14,998 finished startpos games produced 23,290 perhaps
prefixes. With whole-game lines of that length, the engine's fixed capacities
are `PE_PFX_MAX 24576` lines, `PE_PFX_MOVES 768` plies, `FOREST_SIZE 1<<24`
runtime entries, and a 256 MB perhaps JSON cap; the JSON is written compactly.
