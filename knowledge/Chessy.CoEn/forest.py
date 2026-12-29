#!/usr/bin/env python3
"""Chessy forest archive: whole-game `perhaps` lines stored in SQLite shards.

Every `.db` under `forest/perhaps/` holds a table `perhaps` and is kept smaller
than MAX_DB_BYTES (90 MB, below the 100 MB limit).  The C engine reads these
shards directly via `CHESSY_PERHAPS` (default `forest/perhaps`).
"""
from __future__ import annotations

import argparse
import multiprocessing as mp
import os
import re
import sqlite3
import struct
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

RESULTS = {"1-0": "white", "0-1": "black", "1/2": "draw", "1/2-1/2": "draw"}
UCI = re.compile(r"[a-h][1-8][a-h][1-8][qrbn]?\Z")
MAX_DB_BYTES = 90_000_000
SCHEMA = """
CREATE TABLE IF NOT EXISTS perhaps (
    side TEXT NOT NULL,
    result TEXT NOT NULL,
    observations INTEGER NOT NULL,
    length INTEGER NOT NULL,
    moves BLOB NOT NULL,
    source TEXT NOT NULL,
    UNIQUE (side, result, moves)
)
"""
UPSERT = """
INSERT INTO perhaps (side, result, observations, length, moves, source)
VALUES (?, ?, ?, ?, ?, ?)
ON CONFLICT(side, result, moves) DO UPDATE SET
    observations = observations + excluded.observations
"""
PROMO_TO_CODE = {"n": 2, "b": 3, "r": 4, "q": 5}
CODE_TO_PROMO = {2: "n", 3: "b", 4: "r", 5: "q"}


def parse_game_line(line: str):
    fields = line.split()
    if not fields or fields[0] not in RESULTS:
        return None
    result = RESULTS[fields[0]]
    chessy_color = None
    moves = []
    for token in fields[1:]:
        if token.startswith("@chessy="):
            value = token.split("=", 1)[1]
            if value in ("white", "black"):
                chessy_color = value
        elif token.startswith("@"):
            continue
        else:
            moves.append(token)
    if not moves or any(not UCI.fullmatch(m) for m in moves):
        return None
    return result, moves, chessy_color


def perhaps_sides_for(game):
    """A loss is the winner's winning line, a draw is kept for both sides,
    and a Chessy win is skipped (nothing to teach)."""
    if game["result"] == "draw":
        return ["white", "black"]
    color = game.get("chessy_color")
    if color:
        return [] if game["result"] == color else [game["result"]]
    return [game["result"]]


def sort_perhaps(perhaps):
    return sorted(perhaps,
                  key=lambda x: (x["side"], 0 if x["result"] == "win" else 1,
                                 " ".join(x["moves"])))


def perhaps_from_records(records):
    """Merge identical (side, result, whole move line) records into one entry
    whose observation count grows; nothing is replayed or diagnosed."""
    by_key = {}
    for record in records:
        if not record["moves"]:
            continue
        for side in perhaps_sides_for(record):
            result = "draw" if record["result"] == "draw" else "win"
            moves = list(record["moves"])
            key = (side, result, " ".join(moves))
            previous = by_key.get(key)
            if previous is None:
                by_key[key] = {"side": side, "moves": moves, "length": len(moves),
                               "result": result, "source": record["source"],
                               "observations": 1}
            else:
                previous["observations"] += 1
    return sort_perhaps(list(by_key.values()))


def _sq(text):
    return (ord(text[0]) - 97) + 8 * (ord(text[1]) - 49)


def pack_moves(moves):
    """Pack UCI moves as little-endian uint16: from | to<<6 | promo<<12."""
    codes = []
    for m in moves:
        code = _sq(m[:2]) | (_sq(m[2:4]) << 6)
        if len(m) > 4:
            code |= PROMO_TO_CODE[m[4].lower()] << 12
        codes.append(code)
    return struct.pack(f"<{len(codes)}H", *codes)


def unpack_moves(blob):
    blob = bytes(blob)
    n = len(blob) // 2
    codes = struct.unpack(f"<{n}H", blob[:2 * n])
    out = []
    for code in codes:
        frm, to, promo = code & 63, (code >> 6) & 63, (code >> 12) & 7
        uci = (chr(97 + (frm & 7)) + str(1 + (frm >> 3)) +
               chr(97 + (to & 7)) + str(1 + (to >> 3)))
        if promo in CODE_TO_PROMO:
            uci += CODE_TO_PROMO[promo]
        out.append(uci)
    return out


def perhaps_dbs(root):
    pdir = Path(root) / "perhaps"
    if not pdir.is_dir():
        return []
    found = []
    for p in pdir.glob("perhaps-*.db"):
        m = re.fullmatch(r"perhaps-(\d+)\.db", p.name)
        if m:
            found.append((int(m.group(1)), p))
    return [p for _, p in sorted(found)]


def iter_perhaps_rows(root):
    """Yield (side, result, observations, blob, source) from every shard."""
    for db in perhaps_dbs(root):
        con = sqlite3.connect(f"file:{db}?mode=ro", uri=True)
        try:
            yield from con.execute(
                "SELECT side, result, observations, moves, source FROM perhaps").fetchall()
        except sqlite3.Error:
            pass
        finally:
            con.close()


class ShardWriter:
    """Writes `perhaps` rows into shards, each capped by max_db_bytes via SQLite's
    own PRAGMA max_page_count.  Rows already present in a shard merge their
    observation count there; new rows go to the newest non-full shard (or a new
    one when full)."""

    def __init__(self, root, max_db_bytes=MAX_DB_BYTES):
        if max_db_bytes < 16384:
            raise ValueError("max_db_bytes must be at least 16384")
        self.root = Path(root)
        self.dir = self.root / "perhaps"
        self.dir.mkdir(parents=True, exist_ok=True)
        self.max_db_bytes = int(max_db_bytes)
        self.page_count = self.max_db_bytes // 4096
        self.existing = perhaps_dbs(self.root)
        self.next_index = 0
        if self.existing:
            self.next_index = max(int(p.stem.split("-")[1]) for p in self.existing) + 1
        # Locations of stored keys are filled lazily so adding one game to a
        # multi-shard archive does not read every row's moves blob.
        self.location = {}
        self.location_loaded = False
        self.con = None
        self.cur_path = None

    def _connect(self, path):
        con = sqlite3.connect(str(path), isolation_level=None)
        con.execute("PRAGMA page_size = 4096")
        con.execute("PRAGMA synchronous = OFF")
        con.execute(SCHEMA)
        size_pages = path.stat().st_size // 4096
        con.execute(f"PRAGMA max_page_count = {max(self.page_count, size_pages)}")
        return con

    def _load_location(self):
        if self.location_loaded:
            return
        for db in self.existing:
            con = self._connect(db)
            try:
                for key in con.execute("SELECT side, result, moves FROM perhaps"):
                    self.location.setdefault((key[0], key[1], bytes(key[2])), db)
            finally:
                con.close()
        self.location_loaded = True

    def _find_in_shards(self, keys):
        """Return {key: shard_path} for the given keys found in existing shards."""
        found = {}
        keys = set(keys)
        for db in self.existing:
            if not keys:
                break
            con = self._connect(db)
            try:
                for key in keys:
                    row = con.execute(
                        "SELECT 1 FROM perhaps WHERE side=? AND result=? AND moves=? LIMIT 1",
                        (key[0], key[1], key[2])).fetchone()
                    if row is not None:
                        found[key] = db
            finally:
                con.close()
            keys -= set(found)
        return found

    def _close_current(self):
        if self.con is not None:
            self.con.close()
            self.con = None
            self.cur_path = None

    def _open_new_shard(self):
        self._close_current()
        path = self.dir / f"perhaps-{self.next_index:03d}.db"
        self.next_index += 1
        self.con = self._connect(path)
        self.cur_path = path
        self.existing.append(path)
        return path

    def add_rows(self, rows):
        """rows: iterable of (side, result, obs, blob, source); returns number of
        distinct (side, result, blob) entries written."""
        merged = {}
        for side, result, obs, blob, source in rows:
            blob = bytes(blob)
            if side not in ("white", "black") or result not in ("win", "draw") or not blob:
                continue
            key = (side, result, blob)
            if key in merged:
                merged[key][0] += obs
            else:
                merged[key] = [int(obs), str(source)]
        if not merged:
            self._close_current()
            return 0

        # Route existing rows back to their shard; collect new rows together.
        uncached = [k for k in merged if k not in self.location]
        if uncached:
            if len(uncached) > 256:
                self._load_location()
            else:
                self.location.update(self._find_in_shards(uncached))
        by_shard = {}
        fresh = []
        for key, (obs, source) in merged.items():
            target = self.location.get(key)
            if target is not None:
                by_shard.setdefault(target, []).append((key, obs, source))
            else:
                fresh.append((key, obs, source))

        def write_batch(con, items):
            con.executemany(
                UPSERT,
                [(k[0], k[1], obs, len(k[2]) // 2, k[2], src) for k, obs, src in items],
            )

        for db, items in by_shard.items():
            c2 = self._connect(db)
            try:
                write_batch(c2, items)
            finally:
                c2.close()

        # Fresh rows go to the newest existing shard that still has room, then
        # to new shards.  Each row is autocommitted, so SQLITE_FULL on insert
        # never rolls back rows already written and rotation is immediate.
        i = 0
        full_shards = set()
        while i < len(fresh):
            if self.con is None:
                reusable = next((p for p in reversed(self.existing) if p not in full_shards), None)
                if reusable is not None:
                    self.con = self._connect(reusable)
                    self.cur_path = reusable
                    inserted_here = 1   # pre-existing shard: never blame one big row
                else:
                    self._open_new_shard()
                    inserted_here = 0
            key, obs, source = fresh[i]
            params = (key[0], key[1], obs, len(key[2]) // 2, key[2], source)
            try:
                self.con.execute(UPSERT, params)
                self.location[key] = self.cur_path
                inserted_here += 1
                i += 1
            except sqlite3.OperationalError as exc:
                if getattr(exc, "sqlite_errorcode", None) != sqlite3.SQLITE_FULL:
                    self._close_current()
                    raise
                was_full = self.cur_path
                self._close_current()
                full_shards.add(was_full)
                if inserted_here == 0:
                    raise ValueError("max_db_bytes too small to hold a single row")
        self._close_current()
        return len(merged)


PGN_EXTRACT = Path(__file__).resolve().parent / "forest" / "pgn-extract-17-21" / "pgn-extract" / "pgn-extract"
PGN_TAG = re.compile(r'\[(\w+)\s+"(.*)"\]\s*\Z')


def records_from_pgn(paths, chessy_name="chessy"):
    """Turn PGN files into game records with pgn-extract -Wuci (validates move
    text and writes UCI moves).  Games tagged with Chessy's name follow the
    tagged .game rules; other games are untagged records."""
    executable = os.environ.get("PGN_EXTRACT", PGN_EXTRACT)
    if not Path(executable).is_file():
        print(f"forest: pgn-extract not found at {executable}; build it or set PGN_EXTRACT",
              file=sys.stderr)
        return []
    with TemporaryDirectory(prefix=".forest-pgn-", dir=Path(__file__).resolve().parent) as tmp:
        output = Path(tmp) / "uci.pgn"
        try:
            proc = subprocess.run([str(executable), f"-o{output}", "-Wuci", "-C", "-V", "-N", *map(str, paths)],
                                  stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
                                  text=True, errors="replace")
        except OSError as exc:
            print(f"forest: cannot run {executable}: {exc}", file=sys.stderr)
            return []
        if proc.returncode != 0 or not output.is_file():
            print(f"forest: pgn-extract failed: {proc.stderr.strip()}", file=sys.stderr)
            return []
        lines = output.read_text(encoding="utf-8", errors="replace").splitlines()
    wanted = chessy_name.strip().casefold()
    tags, moves, records = {}, [], []
    for line in lines + [""]:
        match = PGN_TAG.match(line.strip())
        if match:
            tags[match[1]] = match[2]
        elif line.strip():
            # pgn-extract -Wuci emits uppercase promotion pieces; UCI and the
            # C engine's move_to_str use lowercase.
            moves.extend(token.lower() for token in line.split())
        else:
            # Blank line: separates tags from movetext, or ends movetext.
            # Only reset once moves have been read so tags survive to the moves.
            if not moves:
                continue
            # Lines with a FEN setup cannot be replayed from the initial position.
            if "FEN" not in tags and tags.get("SetUp") != "1" and moves[-1] in RESULTS:
                colours = [colour for colour in ("White", "Black")
                           if tags.get(colour, "").strip().casefold() == wanted]
                records.append({"result": RESULTS[moves[-1]], "moves": moves[:-1],
                                "chessy_color": colours[0].lower() if len(colours) == 1 else None,
                                "source": f"{paths[0]}:{len(records) + 1}"})
            tags, moves = {}, []
    return records


def add(args):
    """Append recorded games to forest/perhaps SQLite shards as-is."""
    root = Path(args.forest).resolve()
    paths = [Path(path) for path in args.games]
    records, status = [], 0
    for path in paths:
        if path.suffix.lower() == ".pgn":
            found = records_from_pgn([path], getattr(args, "chessy_name", "chessy"))
            if not found:
                print(f"forest: no finished game in {path} survived pgn-extract", file=sys.stderr)
                status = 1
            records.extend(found)
            continue
        try:
            lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
            first = lines[0] if lines else ""
        except OSError:
            first = ""
        parsed = parse_game_line(first) if first else None
        if not parsed:
            print(f"forest: no usable game record in {path}", file=sys.stderr)
            status = 1
            continue
        records.append({"result": parsed[0], "moves": parsed[1], "chessy_color": parsed[2],
                        "source": str(path)})
    entries = perhaps_from_records(records)
    if not entries:
        print(f"forest: {' '.join(map(str, paths))} has no non-win lines to keep; "
              "perhaps keeps opponent wins and draws only")
        return status
    max_db_bytes = getattr(args, "max_db_bytes", None) or MAX_DB_BYTES
    writer = ShardWriter(root, max_db_bytes)
    count = writer.add_rows(
        (e["side"], e["result"], e["observations"], pack_moves(e["moves"]), e["source"])
        for e in entries)
    print(f"forest: added {count} perhaps entr(ies) from {' '.join(map(str, paths))} "
          f"into SQLite shards in {writer.dir}")
    return status


def show(args):
    root = Path(args.forest).resolve()
    items = sorted(iter_perhaps_rows(root),
                   key=lambda x: (x[0], 0 if x[1] == "win" else 1, x[3]))
    print(f"perhaps: {len(items)}")
    shown = items if args.all else items[:args.limit]
    for side, result, obs, blob, _source in shown:
        print(f"  side={side} result={result} seen={obs} length={len(blob) // 2} "
              f"{' '.join(unpack_moves(blob))}")
    if len(shown) < len(items):
        print(f"  ... {len(items) - len(shown)} more (use --all)")
    return 0


# --- Scid 4 (.si4 index + .sg4 game blobs) import ---
# Piece-list square order at the standard initial position; Scid move bytes are
# (piece_list_index << 4) | move_code, so piece identity is tracked by index.
PAWN_SQDIFF = (7, 8, 9, 7, 8, 9, 7, 8, 9, 7, 8, 9, 7, 8, 9, 16)
PAWN_PROMO = (0, 0, 0, 5, 5, 5, 4, 4, 4, 3, 3, 3, 2, 2, 2, 0)
KNIGHT_SQDIFF = (0, -17, -15, -10, -6, 6, 10, 15, 17, 0, 0, 0, 0, 0, 0, 0)
KING_SQDIFF = (0, -9, -8, -7, -1, 1, 7, 8, 9)
STD_LIST0 = (4, 0, 1, 2, 3, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15)
STD_LIST1 = (60, 56, 57, 58, 59, 61, 62, 63, 48, 49, 50, 51, 52, 53, 54, 55)


def decode_scid_blob(blob):
    """Decode a startpos Scid 4 .sg4 blob's main line into packed Move ints
    (from | to<<6 | promo<<12).  Variations, NAGs and comments are skipped."""
    n = len(blob)
    pos = 0
    while True:
        if pos >= n:
            raise ValueError("truncated tag block")
        b = blob[pos]
        pos += 1
        if b == 0:
            break
        if b == 255:
            pos += 3
            continue
        if b <= 240:
            pos += b
        pos += 1 + blob[pos]
    if pos >= n or (blob[pos] & 1):
        raise ValueError("unsupported start position")
    pos += 1

    # Mailbox board: white pieces 1..6 (P,N,B,R,Q,K), black pieces +8; turn 0/1.
    bb = [0] * 64
    init_w = (6, 4, 2, 3, 5, 3, 2, 4)
    for i, sq in enumerate(STD_LIST0[:8]):
        bb[sq] = init_w[i]
    for sq in range(8, 16):
        bb[sq] = 1
    for i, sq in enumerate(STD_LIST1[:8]):
        bb[sq] = init_w[i] + 8
    for sq in range(48, 56):
        bb[sq] = 9

    turn, ep_sq = 0, -1
    lst0, lst1 = list(STD_LIST0), list(STD_LIST1)
    cnt0 = cnt1 = 16
    out = []
    last_move = False
    pre = None
    stack = []
    var_depth = 0
    budget = 8 * n + 100000

    while True:
        budget -= 1
        if budget < 0 or pos >= n:
            raise ValueError("corrupt move stream")
        b = blob[pos]
        pos += 1
        if b == 15:                      # END_GAME (control codes 11..15 are whole bytes)
            if stack:
                raise ValueError("end of game inside a variation")
            return out
        if b == 11:                      # NAG (+1 byte)
            pos += 1
            continue
        if b == 12:                      # COMMENT (text lives after END_GAME)
            continue
        if b == 13:                      # START variation replacing last move
            if not last_move:
                raise ValueError("variation before any move in line")
            is_boundary = var_depth == 0
            stack.append((bb, turn, ep_sq, lst0, lst1, cnt0, cnt1, pre, is_boundary))
            if is_boundary:
                var_depth = 1
            bb = pre[0]
            turn, ep_sq = pre[1], pre[2]
            lst0, lst1, cnt0, cnt1 = list(pre[3]), list(pre[4]), pre[5], pre[6]
            pre = None
            last_move = False
            continue
        if b == 14:                      # END variation: restore parent line
            if not stack:
                raise ValueError("unmatched variation end")
            fbb, turn, ep_sq, l0, l1, cnt0, cnt1, _pre, is_boundary = stack.pop()
            if is_boundary:
                var_depth = 0
            bb = fbb[:]
            lst0, lst1 = l0[:], l1[:]
            # pre/last_move belong to the frame pushed by START, unchanged below
            pre = _pre
            last_move = True
            continue

        off = 8 if turn else 0
        pidx, code = b >> 4, b & 15
        if turn == 0:
            if pidx >= cnt0:
                raise ValueError("white piece index out of range")
            frm = lst0[pidx]
        else:
            if pidx >= cnt1:
                raise ValueError("black piece index out of range")
            frm = lst1[pidx]
        piece = bb[frm]
        if piece == 0 or piece < off or piece >= off + 8:
            raise ValueError("piece color mismatch at from")
        pt = piece if piece < 8 else piece - 8
        if pt == 1:
            to = frm + PAWN_SQDIFF[code] if not turn else frm - PAWN_SQDIFF[code]
            promo = PAWN_PROMO[code]
        elif pt == 2:
            to, promo = frm + KNIGHT_SQDIFF[code], 0
        elif pt == 3:
            fd = (code & 7) - (frm & 7)
            to, promo = (frm - 7 * fd if code >= 8 else frm + 9 * fd), 0
        elif pt == 5:
            if code == (frm & 7):
                if pos >= n:
                    raise ValueError("truncated queen move")
                to, pos = blob[pos] - 64, pos + 1
            elif code >= 8:
                to = ((code - 8) << 3) | (frm & 7)
            else:
                to = ((frm >> 3) << 3) | code
            promo = 0
        elif pt == 4:
            to = ((code - 8) << 3) | (frm & 7) if code >= 8 else ((frm >> 3) << 3) | code
            promo = 0
        elif pt == 6:
            if code == 0 or code > 10:
                raise ValueError("bad king code")
            if code <= 8:
                to = frm + KING_SQDIFF[code]
            elif code == 9:
                to = (frm >> 3) * 8 + 2
            else:
                to = (frm >> 3) * 8 + 6
            promo = 0
        else:
            raise ValueError("bad piece type")
        if to < 0 or to >= 64:
            raise ValueError("destination off board")

        pre = (bb[:], turn, ep_sq, lst0[:], lst1[:], cnt0, cnt1)
        new_ep = -1
        if pt == 1 and (to - frm == 16 or frm - to == 16):
            new_ep = (frm + to) >> 1
        cap_sq = -1
        if pt == 1 and to == ep_sq and bb[to] == 0 and (to & 7) != (frm & 7):
            cap_sq = (to & 7) | (frm & 56)
            bb[cap_sq] = 0
        elif bb[to] != 0:
            cap_sq = to
        bb[frm] = 0
        bb[to] = (promo if promo else pt) + off
        ep_sq = new_ep
        turn ^= 1

        side_w = off == 0
        if side_w:
            lst0[pidx] = to
        else:
            lst1[pidx] = to
        if pt == 6 and (code == 9 or code == 10):
            if code == 10:
                rfrom, rto = (7, 5) if side_w else (63, 61)
            else:
                rfrom, rto = (0, 3) if side_w else (56, 59)
            if side_w:
                ri = lst0.index(rfrom, 0, cnt0)
                lst0[ri] = rto
            else:
                ri = lst1.index(rfrom, 0, cnt1)
                lst1[ri] = rto
            bb[rfrom] = 0
            bb[rto] = 4 + off
        if cap_sq >= 0:
            if side_w:
                cnt1 -= 1
                ci = lst1.index(cap_sq, 0, cnt1 + 1)
                lst1[ci] = lst1[cnt1]
            else:
                cnt0 -= 1
                ci = lst0.index(cap_sq, 0, cnt0 + 1)
                lst0[ci] = lst0[cnt0]
        last_move = True
        if var_depth == 0:
            out.append(frm | (to << 6) | (promo << 12))
    # unreachable


def scid_select_longest(si_path, count):
    """Pick the `count` longest non-discard/non-random standard-start games from
    a Scid .si4 index: returns (game_index, offset, blob_len, plies, result)
    sorted by descending ply count (ties by ascending game index)."""
    import numpy as np
    si_path = Path(si_path)
    data = si_path.read_bytes()
    if len(data) < 182 or data[:7] != b"Scid.si":
        raise ValueError(f"{si_path} is not a Scid 4 index")
    num_games = int.from_bytes(data[14:17], "big")
    if len(data) < 182 + 47 * num_games:
        raise ValueError(f"{si_path} is truncated")
    arr = np.frombuffer(data, dtype=np.uint8, count=47 * num_games, offset=182).reshape(-1, 47)
    a = arr.astype(np.int64)
    flags = (a[:, 7] << 8) | a[:, 8]
    res = a[:, 21] >> 4
    nm = a[:, 37] | ((a[:, 38] >> 6) << 8)
    off = (a[:, 0] << 24) | (a[:, 1] << 16) | (a[:, 2] << 8) | a[:, 3]
    ln = (a[:, 4] << 8) | a[:, 5] | ((a[:, 6] & 0x80) << 9)
    mask = ((flags & 9) == 0) & (res >= 1) & (res <= 3) & (nm > 0)
    idx = np.nonzero(mask)[0]
    order = idx[np.lexsort((idx, -nm[idx]))][:count]
    return [(int(g), int(off[g]), int(ln[g]), int(nm[g]), int(res[g])) for g in order]


_scid_fd = -1


def _scid_worker_init(sg_path):
    global _scid_fd
    _scid_fd = os.open(str(sg_path), os.O_RDONLY)


def _scid_worker(task):
    g, off, ln, nm, res = task
    blob = os.pread(_scid_fd, ln, off)
    if len(blob) != ln:
        return None
    try:
        mvs = decode_scid_blob(blob)
    except (ValueError, IndexError):
        return None
    if len(mvs) != nm or not mvs:
        return None
    return g, res, struct.pack(f"<{len(mvs)}H", *mvs)


def import_scid(args):
    root = Path(args.forest).resolve()
    sdir = Path(args.dir)
    si_path = sdir / f"{args.name}.si4"
    sg_path = sdir / f"{args.name}.sg4"
    selected = scid_select_longest(si_path, args.count)
    if not selected:
        print(f"forest: no selectable games in {si_path}", file=sys.stderr)
        return 1
    plies = [t[3] for t in selected]
    print(f"forest: decoding {len(selected)} longest games from {sg_path} "
          f"({min(plies)}-{max(plies)} plies)", file=sys.stderr)
    workers = min(8, os.cpu_count() or 1, len(selected))
    rows, decoded, skipped = [], 0, 0
    with mp.Pool(processes=workers, initializer=_scid_worker_init,
                 initargs=(str(sg_path),)) as pool:
        for got in pool.imap_unordered(_scid_worker, selected, chunksize=32):
            if got is None:
                skipped += 1
                continue
            g, res, blob = got
            decoded += 1
            source = f"{args.name}.db#{g}"
            if res == 3:
                rows.append(("white", "draw", 1, blob, source))
                rows.append(("black", "draw", 1, blob, source))
            else:
                rows.append(("white" if res == 1 else "black", "win", 1, blob, source))
            if (decoded + skipped) % 10000 == 0:
                print(f"forest: processed {decoded + skipped}/{len(selected)} games", file=sys.stderr)
    writer = ShardWriter(root, getattr(args, "max_db_bytes", None) or MAX_DB_BYTES)
    entries = writer.add_rows(rows)
    sizes = [f"{p.name}={p.stat().st_size // (1024 * 1024)}MB" for p in perhaps_dbs(root)]
    print(f"forest: imported {decoded} Scid games ({skipped} skipped) -> {entries} new/merged "
          f"perhaps rows across {len(sizes)} shard(s): {', '.join(sizes)}")
    return 0


def main():
    parser = argparse.ArgumentParser(description="Chessy forest archive (SQLite)")
    parser.add_argument("--forest", default=str(Path(__file__).resolve().parent / "forest"),
                        help="forest data directory (default: beside forest.py)")
    sub = parser.add_subparsers(dest="command", required=True)
    p = sub.add_parser("add", help="append recorded games to perhaps as-is (SQLite)")
    p.add_argument("games", metavar="game", nargs="+",
                   help=".game file written after a finished game, or a .pgn file (via pgn-extract)")
    p.add_argument("--chessy-name", default="chessy",
                   help="White/Black PGN tag that marks the side Chessy played (default: chessy)")
    p.add_argument("--max-db-bytes", type=int, default=MAX_DB_BYTES,
                   help=f"maximum size of each SQLite shard (default: {MAX_DB_BYTES})")
    p.set_defaults(func=add)
    p = sub.add_parser("show", help="show perhaps lines")
    p.add_argument("--limit", type=int, default=20, help="entries to show (default: 20)")
    p.add_argument("--all", action="store_true", help="show every entry")
    p.set_defaults(func=show)
    p = sub.add_parser("import-scid", help="import the longest games from a Scid 4 database")
    p.add_argument("--dir", default="/media/evgeney/bkp1/Chess.db",
                   help="directory holding <name>.si4 and <name>.sg4")
    p.add_argument("--name", default="Engines", help="Scid base name (default: Engines)")
    p.add_argument("--count", type=int, default=60000,
                   help="number of longest games to import (default: 60000)")
    p.add_argument("--max-db-bytes", type=int, default=MAX_DB_BYTES,
                   help=f"maximum size of each SQLite shard (default: {MAX_DB_BYTES})")
    p.set_defaults(func=import_scid)
    args = parser.parse_args()
    if args.command == "show" and args.limit < 1:
        parser.error("show --limit must be positive")
    if args.command == "import-scid" and args.count < 1:
        parser.error("import-scid --count must be positive")
    return args.func(args)


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except BrokenPipeError:
        try:
            sys.stdout.close()
        except OSError:
            pass
        raise SystemExit(0)
