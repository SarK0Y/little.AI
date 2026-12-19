# Chessy forest

`forest.py` learns fixed-length prefixes from recorded games. It stores the
human-readable JSON forest and emits `prefixes/stable.tsv`, a compact runtime
index consumed directly by the C engine.

## Build and inspect

```sh
python3 forest.py learn ./games --length 16
python3 forest.py show
```

Only stable entries are exported to the runtime index. Candidate prefixes are
never used during live play.

## Promising wins and draws

Every completed win or draw contributes up to its first `--length` plies to
`forest/perhaps/prefixes.json`, on the side that won (or Chessy's side for a
draw; legacy untagged draws are recorded for both sides). This is a separate
archive: `perhaps/` is not loaded by the engine and does not change `stable.tsv`.

An identical side+move prefix is kept once. A better result replaces its saved
variant: win outranks draw; equal results are compared by higher summed one-ply
net and IC deltas, then lower material-risk and support-break totals, then
higher support delta. These are transparent diagnostic proxies, not a deep
search evaluation. The observation count is retained when a prefix is seen
again. Different move sequences remain separate alternatives.

## Live use

The C engine loads `forest/prefixes/stable.tsv` at startup. For each stable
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
- among safe legal moves, a move supported by a stable branch is preferred;
- if multiple stable branches match, Chessy's existing instinct and move
  evaluation rank their next moves; branch confidence is only a small
  tie-breaker;
- if no stable branch matches, the existing instincts are unchanged.

The UCI `info string Chessy ...` line includes `forest=stable confidence=N`
when the selected move came from a stable branch. `why` also prints the forest
branch and its confidence.

`CHESSY_FOREST` is a file path, not a directory. An absent default index is
silently treated as an empty forest, preserving memoryless/fallback behavior.


#### Live Lichess feedback loop

`lichess_bot.py` finalizes each completed game using the Lichess game-state result,
then invokes `forest.py learn <recording-dir> --length N`. The bot serializes
concurrent learner runs. The C engine loads the absolute runtime-index path at
startup; therefore a forest refreshed after a game is used by the next game, not
retroactively by the engine process that just finished.
