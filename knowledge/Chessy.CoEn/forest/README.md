# Chessy forest

`forest.py` learns fixed-length prefixes from recorded games using the same
Piece Economy paradigm as BF. Every recorded move is scored with a full-width
worst-case reply search (`--pe-depth`, default 4 plies including the played
move), with repeated-piece move costs (`--pe-repeat-cost`, default 32 cp).
King safety is a hard gate; among safe lines, the forest ranks worst-case
Piece Economy first, then repeated-piece cost, then net material loss. It
stores the human-readable JSON forest and emits `prefixes/stable.tsv`, a compact
runtime index consumed directly by the C engine.

## Build and inspect

```sh
python3 forest.py learn ./games --length 16 --pe-depth 4 --pe-repeat-cost 32
python3 forest.py show
```

Stable entries and promising win/draw entries are exported to the runtime
index. Candidate loss-derived prefixes are never used during live play.

## Promising wins and draws

Every completed win or draw contributes up to its first `--length` plies to
`forest/perhaps/prefixes.json`, on the side that won (or Chessy's side for a
draw; legacy untagged draws are recorded for both sides). This is a separate
archive from the stable JSON, but its entries are exported into `stable.tsv`
under the `perhaps_won` and `perhaps_draw` source tags.

Wins and draws are stored as separate tiers, so a draw cannot erase a win and
a win does not erase the draw alternative. Within an identical side/result/move
prefix, a better game replaces its saved variant: higher summed one-ply net and
IC deltas, then lower material-risk and support-break totals, then higher
support delta. These are transparent diagnostic proxies, not a deep-search
evaluation. The observation count is retained when a prefix is seen again.
Different move sequences remain separate alternatives.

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


#### Live Lichess feedback loop

`lichess_bot.py` finalizes each completed game using the Lichess game-state result,
then invokes `forest.py learn <recording-dir> --length N`. The bot serializes
concurrent learner runs. The learner refreshes the four-tier runtime index;
the C engine loads the absolute index path at startup, so a forest refreshed
after a game is used by the next game, not retroactively by the engine process
that just finished.
