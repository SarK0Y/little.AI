# Chessy forest (`forest/perhaps` in SQLite)

The forest archive is a set of SQLite shard files under `forest/perhaps/`. Each
shard holds whole-game lines in one table `perhaps`, and the C engine reads the
shards directly at startup (`CHESSY_PERHAPS`, default `forest/perhaps`).

There are no stable prefixes, no `learn` step, no `stable.tsv`, no
`prefixes.json` and no `observations.json`. Games are stored exactly as they
were played — no replay, no diagnosis, no quality scoring in Python.

SQLite comes from the system library: the engine includes `<sqlite3.h>` and
links with `-lsqlite3`, and `forest.py` uses Python's standard `sqlite3` module
(it does not build `~/Downloads/sqlite-src-3550000.zip`, and does not need
`python-chess`; `numpy` is imported only for Scid `.si4` index scanning).
`pgn-extract` (already in `forest/pgn-extract-17-21/`) is used only for `.pgn`
inputs.

## Schema and move encoding

Every shard `perhaps/perhaps-NNN.db` (or any `*.db` placed in the directory)
has this table (`forest.SCHEMA`):

```sql
CREATE TABLE IF NOT EXISTS perhaps (
    side TEXT NOT NULL,          -- 'white' or 'black' (the side that achieved result)
    result TEXT NOT NULL,        -- 'win' or 'draw'
    observations INTEGER NOT NULL,
    length INTEGER NOT NULL,     -- whole game length in plies (half-moves)
    moves BLOB NOT NULL,
    source TEXT NOT NULL,        -- file path, or '<name>.db#<game_index>' for Scid
    UNIQUE (side, result, moves)
)
```

`moves` is a packed little-endian `uint16` array (`len = 2 * length` bytes):

```
code = from_square | (to_square << 6) | (promo << 12)
```

Squares are `a1 = 0, b1 = 1, ..., h8 = 63` (`file_index + 8 * rank_index`).
`promo` is `0` for ordinary moves and `n=2, b=3, r=4, q=5` for promotions —
the same bit layout as `MV(f, t, pr)` in `chess.h`. Python helpers
`forest.pack_moves(moves_uci)` / `forest.unpack_moves(blob)` convert between
lowercase UCI strings (e.g. `"b7a8q"`) and this BLOB.

## Keeping every `.db` under 100 MB

`MAX_DB_BYTES = 90_000_000` (90 MB, below the 100 MB limit; `--max-db-bytes`
overrides it, minimum `16384`).

- Each connection sets `PRAGMA page_size = 4096` and
  `PRAGMA max_page_count = max(max_db_bytes // 4096, current_pages)` (an existing
  larger file's page count is never lowered below what it already occupies).
- Connections run in autocommit (`isolation_level=None`) with
  `PRAGMA synchronous = OFF`: each row is committed on its own, so hitting
  `PRAGMA max_page_count` (`SQLITE_FULL`) never rolls back rows already written
  and leaves no `-journal` files behind.
- `ShardWriter` writes new rows to the newest non-full shard and rotates to the
  next `perhaps-NNN.db` when SQLite raises `SQLITE_FULL`. On a pre-existing
  shard that turns out to be full, it rotates instead of failing.
- Rows are identified by `(side, result, moves)`. Re-adding an identical key
  updates it **in the shard where it already lives**
  (`ON CONFLICT(side, result, moves) DO UPDATE SET observations = observations + excluded.observations`)
  and never creates a cross-shard duplicate. Only genuinely new keys are placed
  in the newest shard with room. Locations of existing keys are found by indexed
  point queries for small batches (`<= 256` new keys) or one bulk pass over the
  key columns for large batches, so adding one game never rewrites the archive.
- If `max_db_bytes` is too small to hold even a single row in an empty shard,
  `ShardWriter` raises `ValueError`.

## What is stored

`perhaps_sides_for` decides which rows a recorded game contributes:

- A game **Chessy lost** (or an untagged loss): the winner's line is stored as
  `side=<winner>, result='win'`.
- A **draw**: the line is stored twice, once for `side='white'` and once for
  `side='black'`, both with `result='draw'`.
- A game **Chessy won**: skipped (a game we can already win has nothing to teach).

Chessy's color comes from the `@chessy=white|black` token in a `.game` record or
from the `White` / `Black` PGN tag matching `--chessy-name` (case-insensitive).
The full move list of the game is kept (`length` equals the number of plies).

## CLI

Global option `--forest DIR` defaults to `forest/` beside `forest.py`; shards
are written to `DIR/perhaps/`.

```sh
# Add finished .game records (and/or .pgn files), stored as-is
python3 forest.py add ./games/game-id.game
python3 forest.py add a.game b.game --forest ./forest
python3 forest.py add ./games.pgn --chessy-name ChessyBot

# Inspect stored lines
python3 forest.py show --limit 20
python3 forest.py show --all

# Import the longest games from a Scid 4 database (.si4 index + .sg4 blobs)
python3 forest.py import-scid --dir /media/evgeney/bkp1/Chess.db --name Engines --count 60000
```

`.pgn` files go through `pgn-extract -Wuci -C -V -N` (path from `PGN_EXTRACT`,
default `forest/pgn-extract-17-21/pgn-extract/pgn-extract`; working files are
created in a temporary `.forest-pgn-*` dir beside `forest.py` and removed).
Move text is validated by `pgn-extract` and emitted in lowercase UCI; comments,
variations and NAGs are stripped. Unfinished games (`*`), games with `[FEN ...]`
or `[SetUp "1"]`, and games rejected by `pgn-extract` are skipped. If a `.pgn`
yields no finished game, `add` exits with status `1` and leaves the shards
unchanged.

### Scid import details (`import-scid`)

- `scid_select_longest` reads `<dir>/<name>.si4` (182-byte header starting with
  `Scid.si`, game count big-endian at bytes 14:17, 47-byte game records from
  offset 182). It skips deleted/random-flagged games and non-`1..3` results and
  picks the `--count` highest ply counts (`nm = byte37 | (byte38 >> 6) << 8`,
  ties broken by ascending game index).
- Worker processes `pread` the corresponding byte ranges (`off` bytes 0..3
  big-endian, `len` bytes 4..5) from `<dir>/<name>.sg4` read-only and decode the
  main line (`decode_scid_blob`): tag block and flags skipped (non-standard start
  positions rejected), variations (`13`/`14`) skipped and restored, NAGs (`11`)
  and comment markers (`12`) skipped, `15` ends the game. A game is kept only if
  it decodes cleanly and yields exactly `nm` moves.
- Result `1` (`1-0`) → `('white', 'win')`, result `2` (`0-1`) → `('black', 'win')`,
  result `3` (draw) → both `('white', 'draw')` and `('black', 'draw')`.
  Source is recorded as `<name>.db#<index>`.

## The checked-in `forest/perhaps/` archive

Built from the 60,000 longest games of `/media/evgeney/bkp1/Chess.db/Engines`
plus the non-duplicate lines from the earlier 15,000-game archive:

- **59,995** of the 60,000 selected Scid games imported (5 source blobs failed
  decoding or ply-count verification and were skipped); stored lines are
  **343–721 plies** long. They produced **91,595** `perhaps` rows (draws stored
  for both sides).
- **153** additional non-duplicate legacy rows were merged in (23,247 of the
  23,400 previous rows already appeared among the Scid lines), giving
  **91,748 rows total** across 4 shards, every one below 100 MB:

| Shard | Size (bytes) | Rows | Stored line lengths (plies) |
|---|---:|---:|---|
| `perhaps-000.db` | 89,997,312 | 26,288 | 418–721 |
| `perhaps-001.db` | 89,997,312 | 46,861 | 357–419 |
| `perhaps-002.db` | 33,480,704 | 18,446 | 343–358 |
| `perhaps-003.db` | 65,536 | 153 | legacy remainder |

The Scid decoder was cross-checked against `pgn-extract -Wuci` on
`forest/Engines.longest15000.pgn`: 12,149 of 12,150 unique move sequences match
the database BLOBs byte-for-byte.

## How the engine consumes it

- `chessy.c` opens each shard with `SQLITE_OPEN_READONLY` and runs
  `SELECT side, result, observations, moves FROM perhaps`. It never modifies a
  `.db` file, and startup creates no files.
- `CHESSY_PERHAPS` selects the source:
  - unset → directory `forest/perhaps`;
  - a directory → every `*.db` file inside it, in `alphasort` order;
  - a `.db` file path → just that database;
  - `none` or `""` → disables `perhaps` loading (and therefore the derived kick
    list too, since kicks are computed from loaded `perhaps` lines).
- Every line is replayed from the initial position and checked for legality ply
  by ply (`pe_move_legal`). Any line containing an illegal move is dropped at
  load time. Missing directories/files, non-SQLite files and absent tables are
  silently ignored — an absent archive is never an error.
- Fixed engine capacities: `PE_PFX_MAX = 200000` lines loaded (extra rows beyond
  the cap are ignored) and `PE_PFX_MOVES = 768` plies per line (longer lines are
  truncated at load, never fatal). Each line indexes `h`, `form` and `next` at
  positions where its stored `side` is to move, keyed by position hash, so
  transpositions are matched.
- The archive is loaded once per engine process. On this machine, loading
  91,748 lines plus building the kick table takes roughly 7–11 s of startup and
  about 0.9 GB RSS; `CHESSY_PERHAPS=none` skips it (~0.05 s startup). The kick
  builder reports `chessy: forest/perhaps deviations ranked ..., immediate: ...,
  refused: ...` on stderr.
- Live move-choice order (EXACT_PREFIX instinct → `perhaps` prefix → sub-prefix →
  fusion → book → voters → fast attack → policy search) is documented in the
  main `README.md` under "Piece-economy opening guidance" and "Sub-prefix switch".
  Pass `--no-fa` when you want to isolate piece-economy fallback behavior from
  the default racy-assault step, and `CHESSY_KICK=none` to isolate prefix
  guidance from the kick list.

## Live Lichess feedback loop

When launched with `-recording <dir>`, `lichess_bot.py` finalizes each completed
game with its authoritative Lichess result and `@chessy=white|black` tag, then
runs `python3 <bot dir>/forest.py add <record>` (serialized under `FOREST_LOCK`),
which writes shards into `<bot dir>/forest/perhaps/`. Aborted/no-start games and
Chessy wins add nothing. The bot also sets `CHESSY_PERHAPS` for its engine child
to `<bot dir>/forest/perhaps` unless `CHESSY_PERHAPS` is already in the
environment, so the bot works from any working directory. Because the engine
reads the shards once at process startup, a game added after game N is seen by
the new engine process of game N+1, not retroactively by the one that finished.
