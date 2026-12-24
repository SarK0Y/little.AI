#!/usr/bin/env python3
"""Chessy partial learner: mine stable, fixed-length prefixes from recorded games.

The C engine supplies one-ply diagnostics through `chessy forest-line`; this
module does not run a search tree.  Game files remain the source of truth.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
from collections import Counter
from pathlib import Path
from tempfile import TemporaryDirectory

RESULTS = {"1-0": "white", "0-1": "black", "1/2": "draw", "1/2-1/2": "draw"}
UCI = re.compile(r"[a-h][1-8][a-h][1-8][qrbn]?\Z")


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


def collect_games(paths):
    seen = set()
    for path in paths:
        if path.is_dir():
            files = sorted(p for p in path.rglob("*") if p.is_file() and
                           (p.suffix in (".game", ".games") or p.name.endswith(".games")))
        elif path.is_file():
            files = [path]
        else:
            print(f"forest: skipping missing input {path}", file=sys.stderr)
            continue
        for file in files:
            try:
                lines = file.read_text(encoding="utf-8", errors="replace").splitlines()
            except OSError as exc:
                print(f"forest: cannot read {file}: {exc}", file=sys.stderr)
                continue
            try:
                display_file = file.relative_to(Path.cwd())
            except ValueError:
                display_file = file
            for number, line in enumerate(lines, 1):
                parsed = parse_game_line(line)
                if parsed:
                    result, moves, chessy_color = parsed
                    key = (result, tuple(moves), chessy_color)
                    if key not in seen:
                        seen.add(key)
                        yield {"result": result, "moves": moves, "chessy_color": chessy_color,
                               "source": f"{display_file}:{number}"}


def diagnose_many(engine: Path, move_lists, pe_depth=4, pe_repeat_cost=32):
    if not move_lists:
        return []
    env = os.environ.copy()
    env["CHESSY_MEM"] = "none"
    env["CHESSY_BOOK"] = "none"
    env["CHESSY_BOOK_OFF"] = "1"
    env["CHESSY_AP"] = "0"
    env["CHESSY_POC"] = "0"
    env["CHESSY_FATAL"] = "0"
    env["CHESSY_THREAT"] = "0"
    payload = "\n".join(" ".join(moves) for moves in move_lists) + "\n"
    proc = subprocess.run([str(engine), "--piece-economy", "--pe-repeat-cost", str(pe_repeat_cost),
                           "--pe-depth", str(pe_depth), "forest-batch"], input=payload, text=True,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env)
    if proc.returncode:
        raise RuntimeError(proc.stderr.strip() or f"{engine} forest-batch failed")
    decoder = json.JSONDecoder()
    output, offset = [], 0
    while offset < len(proc.stdout):
        while offset < len(proc.stdout) and proc.stdout[offset].isspace():
            offset += 1
        if offset >= len(proc.stdout):
            break
        try:
            value, offset = decoder.raw_decode(proc.stdout, offset)
        except json.JSONDecodeError as exc:
            raise RuntimeError(f"invalid forest-batch output: {exc}") from exc
        output.append(value)
    if len(output) != len(move_lists):
        raise RuntimeError(f"forest-batch returned {len(output)} games for {len(move_lists)} inputs")
    return output


def diagnose(engine: Path, moves, pe_depth=4, pe_repeat_cost=32):
    return diagnose_many(engine, [moves], pe_depth, pe_repeat_cost)[0]


def premises(rows):
    """Return compact, explainable premise flags from existing engine metrics.

    BAD_TEMPO is the negative IC/hold-area delta. BAD_EXCHANGE is a capture
    with negative immediate material net that AL does not accept. BAD_SUPPORT
    is an exposed loose piece or a support-graph loss accompanied by a threat.
    These are diagnostic proxies,
    not claims of exhaustive chess evaluation.
    """
    found = []
    for row in rows:
        flags = []
        if row.get("pe_worst", 0) <= -29000:
            flags.append("KING_UNSAFE")
        if row["ic_delta"] < 0:
            flags.append("BAD_TEMPO")
        atoms = set(row.get("atoms", []))
        if row["gain"] > 0 and row["net"] < 0 and "AL" not in atoms:
            flags.append("BAD_EXCHANGE")
        # Opening pawn moves can legitimately change several protection links.
        # Flag support failure when that loss actually leaves a loose piece
        # exposed, or when a broken graph edge coincides with a concrete threat.
        if ("LOOSE" in atoms and "HANG" in atoms) or (row["ms_delta"] < 0 and row["loss"] > 0):
            flags.append("BAD_SUPPORT")
        if flags:
            found.append({"ply": row["ply"], "move": row["move"],
                          "side": row["side"], "premises": flags,
                          "metrics": {k: row[k] for k in
                                      ("gain", "loss", "net", "al_cost", "ic_delta",
                                       "support", "ms_delta", "ms_broken", "ms_fresh")}})
    return found


def atomic_json(path: Path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(path.suffix + ".tmp")
    tmp.write_text(json.dumps(data, sort_keys=True, separators=(",", ":")) + "\n", encoding="utf-8")
    os.replace(tmp, path)


def game_identity(game):
    payload = "\0".join([game["result"], game.get("chessy_color") or "", *game["moves"]])
    return hashlib.sha256(payload.encode("utf-8")).hexdigest()


def loss_side_for(game):
    if game["result"] == "draw":
        return None
    color = game.get("chessy_color")
    if color:
        return None if color == game["result"] else color
    return "black" if game["result"] == "white" else "white"


def positive_sides_for(game):
    color = game.get("chessy_color")
    if color:
        return [color] if game["result"] == "draw" or game["result"] == color else []
    if game["result"] == "draw":
        return ["white", "black"]
    return [game["result"]]


def perhaps_sides_for(game):
    """Which side a game is recorded for in forest/perhaps.

    The archive holds the games Chessy did not win: a loss is the opponent's
    winning line (the side that beat Chessy), a draw is kept for both sides.
    A Chessy win teaches nothing, so it is not recorded. Legacy untagged
    records are assumed to be losses, like loss_side_for.
    """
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
    """Perhaps prefixes are the recorded games themselves: the whole line of
    every game Chessy did not win, kept exactly as it was played. Nothing is
    diagnosed or scored; only an identical line for the same side and result
    merges, and then just its observation count grows."""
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
                               "game_id": record["id"], "observations": 1}
            else:
                previous["observations"] += 1
    return sort_perhaps(list(by_key.values()))


def write_perhaps(root, perhaps, prefix_length):
    atomic_json(root / "perhaps" / "prefixes.json", {
        "format": 2, "paradigm": "tempo_pe_v1", "prefix_length": prefix_length,
        "length_rule": "length of a prefix == length of the new game it guides + the 2nd moment (2 plies); the engine follows a line only while it still reaches 2 plies beyond the ply the new game has played, then falls back to the original piece-economy behavior",
        "description": "Every game Chessy did not win, stored as-is: a loss is the "
                       "opponent's winning line, a draw is kept for both sides. "
                       "No diagnosis, no quality ranking.",
        "ranking": ["wins and draws are separate tiers",
                    "an identical line merges and its observation count grows"],
        "prefixes": perhaps})


def write_runtime_index(root, stable, perhaps, length):
    """Compact runtime index consumed directly by the C engine. Each row is:
    category side confidence UCI-moves...; the engine indexes each legal
    next move and applies the requested four-level source priority."""
    runtime_index = root / "prefixes" / "stable.tsv"
    runtime_index.parent.mkdir(parents=True, exist_ok=True)
    tmp_index = runtime_index.with_suffix(runtime_index.suffix + ".tmp")
    with tmp_index.open("w", encoding="utf-8") as stream:
        stream.write(f"# Chessy prefix runtime index v3; paradigm=tempo_pe_v1; length={length}"
                     " (perhaps rows keep the whole game: the engine follows a line only while its length "
                     "reaches the length of the new game + the 2nd moment, 2 plies);"
                     " priority=stable_won,stable_draw,perhaps_won,perhaps_draw\n")
        for item in stable:
            for outcome in item.get("validated_results", []):
                category = "stable_won" if outcome == "win" else "stable_draw"
                confidence = item["loss_support"] * 8 + item["positive_validation"] * 4
                stream.write(" ".join([category, item["side"], str(confidence), *item["moves"]]) + "\n")
        for item in perhaps:
            category = "perhaps_won" if item["result"] == "win" else "perhaps_draw"
            confidence = max(1, item["observations"])
            stream.write(" ".join([category, item["side"], str(confidence), *item["moves"]]) + "\n")
    os.replace(tmp_index, runtime_index)
    return runtime_index


def read_json(path, default):
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        return default


PGN_EXTRACT = Path(__file__).resolve().parent / "forest" / "pgn-extract-17-21" / "pgn-extract" / "pgn-extract"
PGN_TAG = re.compile(r'\[(\w+)\s+"(.*)"\]\s*\Z')


def records_from_pgn(paths, chessy_name="chessy"):
    """Turn PGN files into game records with pgn-extract. Its -Wuci output
    keeps every game's tags followed by the UCI moves and the result, and it
    rejects illegal move text, so the lines need no further validation. A game
    whose White or Black tag names Chessy is tagged like a .game record; other
    games stay untagged legacy records. Unfinished games (*) carry no result
    and are skipped."""
    executable = os.environ.get("PGN_EXTRACT", PGN_EXTRACT)
    if not Path(executable).is_file():
        print(f"forest: pgn-extract not found at {executable}; build it or set PGN_EXTRACT",
              file=sys.stderr)
        return []
    with TemporaryDirectory(prefix="forest-pgn-") as tmp:
        output = Path(tmp) / "uci.pgn"
        try:
            proc = subprocess.run([str(executable), f"-o{output}", "-Wuci", *map(str, paths)],
                                  stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
                                  text=True, errors="replace")
        except OSError as exc:
            print(f"forest: cannot run {executable}: {exc}", file=sys.stderr)
            return []
        lines = output.read_text(encoding="utf-8", errors="replace").splitlines()
    if proc.returncode != 0:
        print(f"forest: pgn-extract failed: {proc.stderr.strip()}", file=sys.stderr)
        return []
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
        elif moves:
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
    """Append recorded games to the perhaps prefixes as-is and refresh the
    runtime index. This is the whole post-game step: no replay, no diagnosis,
    no ranking - the recorded line itself is what the engine follows."""
    root = Path(args.forest).resolve()
    paths = [Path(path) for path in getattr(args, "games", None) or [args.game]]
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
            first = path.read_text(encoding="utf-8", errors="replace").splitlines()[0]
        except (OSError, IndexError):
            print(f"forest: cannot read a game line from {path}", file=sys.stderr)
            status = 1
            continue
        parsed = parse_game_line(first)
        if not parsed:
            print(f"forest: no usable game record in {path}", file=sys.stderr)
            status = 1
            continue
        records.append({"result": parsed[0], "moves": parsed[1], "chessy_color": parsed[2],
                        "source": str(path)})
    for record in records:
        record["id"] = game_identity(record)
    entries = perhaps_from_records(records)
    if not entries:
        # Only Chessy wins were recorded; loss games are only ever input to
        # `forest.py learn`.
        print(f"forest: {' '.join(map(str, paths))} is a Chessy win; "
              "perhaps keeps opponent wins and draws only")
        return status
    previous = read_json(root / "perhaps" / "prefixes.json", {})
    by_key = {(e["side"], e["result"], " ".join(e["moves"])): e
              for e in previous.get("prefixes", [])}
    added = 0
    for entry in entries:
        key = (entry["side"], entry["result"], " ".join(entry["moves"]))
        existing = by_key.get(key)
        if existing is None:
            by_key[key] = entry
            added += 1
        else:
            existing["observations"] += 1
    perhaps = sort_perhaps(list(by_key.values()))
    prefix_length = previous.get("prefix_length", 0)
    write_perhaps(root, perhaps, prefix_length)
    stable = read_json(root / "prefixes" / "stable.json", {}).get("prefixes", [])
    runtime_index = write_runtime_index(root, stable, perhaps, prefix_length)
    print(f"forest: added {added} perhaps prefix(es) from {' '.join(map(str, paths))}; "
          f"{len(perhaps)} kept; index {runtime_index}")
    return status


def learn(args):
    root = Path(args.forest).resolve()
    engine = Path(args.engine)
    if not engine.is_absolute() and not engine.exists():
        engine = Path(__file__).resolve().parent / engine
    engine = engine.resolve()
    observations_path = root / "observations.json"

    records = {}
    if observations_path.exists() and not args.reset:
        previous = json.loads(observations_path.read_text(encoding="utf-8"))
        if previous.get("format") not in (1, 2):
            raise RuntimeError(f"unsupported forest observations format in {observations_path}")
        records = {item["id"]: item for item in previous.get("games", [])}
        # Old cached one-ply analyses were trained under the pre-tempo paradigm.
        # Keep their game records, but force every cached game through the new
        # worst-case Piece Economy diagnostic before it can enter the runtime forest.
        if previous.get("format") != 2 or previous.get("paradigm") != "tempo_pe_v1":
            for item in records.values():
                item["analysis_length"] = 0

    incoming = list(collect_games([Path(p).resolve() for p in args.inputs]))
    if not incoming and not records:
        print("forest: no valid recorded games found", file=sys.stderr)
        return 1

    new_count = 0
    for game in incoming:
        ident = game_identity(game)
        if ident in records:
            continue
        records[ident] = {
            "id": ident, "source": game["source"], "result": game["result"],
            "chessy_color": game.get("chessy_color"), "moves": game["moves"],
            "loss_side": loss_side_for(game), "analysis_length": 0,
            "diagnostics": [], "candidate": False, "reason": "not analyzed"}
        new_count += 1

    all_records = list(records.values())
    jobs = []
    for record in all_records:
        if not record.get("loss_side"):
            record["analysis_length"] = args.length
            record["candidate"] = False
            record["diagnostics"] = []
            record.pop("first_bad_ply", None)
            record["reason"] = "not a loss for Chessy's side"
        elif len(record["moves"]) < args.length:
            record["analysis_length"] = args.length
            record["candidate"] = False
            record["diagnostics"] = []
            record.pop("first_bad_ply", None)
            record["reason"] = "game shorter than target prefix"
        elif record.get("analysis_length") != args.length:
            jobs.append(record)

    # Loss replays score the fixed-length slice that feeds stable candidates.
    # Games Chessy did not win are never replayed: their perhaps prefixes
    # store the recorded line exactly as it was played (no diagnosis, no
    # quality pass).
    loss_rows_by_id = {}
    if jobs:
        try:
            all_rows = diagnose_many(engine, [r["moves"][:args.length] for r in jobs],
                                     getattr(args, "pe_depth", 4), getattr(args, "pe_repeat_cost", 32))
        except RuntimeError as exc:
            print(f"forest: batch replay failed: {exc}", file=sys.stderr)
            return 1
        for record, rows in zip(jobs, all_rows):
            loss_rows_by_id[record["id"]] = rows
    for record in jobs:
        rows = loss_rows_by_id[record["id"]]
        record["analysis_length"] = args.length
        if not rows:
            record["diagnostics"] = []
            record["candidate"] = False
            record["reason"] = "illegal or unreadable move line"
            continue
        labels = premises(rows)
        loss_rows = [r for r in labels if r["side"] == record["loss_side"]]
        record["diagnostics"] = loss_rows
        unsafe = [r for r in rows if r["side"] == record["loss_side"]
                  and r.get("pe_worst", 0) <= -29000]
        first_bad = min((r["ply"] for r in unsafe), default=None)
        record["candidate"] = first_bad is None
        record["first_bad_ply"] = first_bad
        record["reason"] = None if record["candidate"] else "king safety failure under worst-case PE search"

    buckets = {}
    report_rows = []
    analyzed_losses = 0
    for record in all_records:
        if record.get("candidate") and record.get("loss_side") and len(record["moves"]) >= args.length:
            prefix = record["moves"][:args.length]
            key = (record["loss_side"], " ".join(prefix))
            entry = buckets.setdefault(key, {"side": record["loss_side"], "moves": prefix,
                                             "loss_games": [], "positive_games": []})
            entry["loss_games"].append(record["source"])
            analyzed_losses += 1
        report_rows.append({"source": record["source"], "result": record["result"],
                            "chessy_color": record.get("chessy_color"),
                            "loss_side": record.get("loss_side"),
                            "candidate": bool(record.get("candidate")),
                            "first_bad_ply": record.get("first_bad_ply"),
                            "diagnostics": record.get("diagnostics", []),
                            "reason": record.get("reason")})

    # A candidate is side-specific: a line that was bad for White can be
    # positively validated by a later win/draw for White on that same line.
    for record in all_records:
        if len(record["moves"]) < args.length:
            continue
        for side in positive_sides_for(record):
            key = (side, " ".join(record["moves"][:args.length]))
            entry = buckets.get(key)
            if entry and record["source"] not in entry["loss_games"]:
                entry["positive_games"].append({"source": record["source"], "result": record["result"]})

    stable, candidates = [], []
    for key, entry in sorted(buckets.items()):
        item = {"side": entry["side"], "moves": entry["moves"], "length": len(entry["moves"]),
                "loss_support": len(set(entry["loss_games"])),
                "positive_validation": len({x["source"] for x in entry["positive_games"]}),
                "loss_games": sorted(set(entry["loss_games"])),
                "positive_games": sorted(entry["positive_games"], key=lambda x: x["source"])}
        positive_outcomes = set()
        for positive in item["positive_games"]:
            outcome = positive["result"]
            positive_outcomes.add("draw" if outcome == "draw" else
                                  "win" if outcome == item["side"] else "loss")
        item["validated_results"] = sorted(x for x in positive_outcomes if x in ("win", "draw"))
        if (item["loss_support"] >= args.min_losses and
                item["positive_validation"] >= args.min_positive):
            item["status"] = "stable"
            stable.append(item)
        else:
            item["status"] = "candidate"
            candidates.append(item)

    perhaps = perhaps_from_records(all_records)

    # Persist the replay cache first. Future calls only analyze newly seen games
    # (or all losses when the requested prefix length changes).
    atomic_json(observations_path, {"format": 2, "paradigm": "tempo_pe_v1",
                                    "prefix_length": args.length,
                                    "games": sorted(all_records, key=lambda x: x["id"])})
    atomic_json(root / "prefixes" / "stable.json", {
        "format": 2, "paradigm": "tempo_pe_v1", "prefix_length": args.length, "prefixes": stable})
    atomic_json(root / "prefixes" / "candidates.json", {
        "format": 2, "paradigm": "tempo_pe_v1", "prefix_length": args.length, "prefixes": candidates})
    write_perhaps(root, perhaps, args.length)
    runtime_index = write_runtime_index(root, stable, perhaps, args.length)

    counts = Counter(r["result"] for r in all_records)
    chessy_counts = Counter()
    game_marks = []
    for record in all_records:
        color = record.get("chessy_color")
        if not color:
            mark = "unknown"
        elif record["result"] == "draw":
            mark = "draw"
        elif record["result"] == color:
            mark = "win"
        else:
            mark = "loss"
        chessy_counts[mark] += 1
        if record["result"] == "draw":
            white_result = black_result = "draw"
        else:
            white_result = "win" if record["result"] == "white" else "loss"
            black_result = "win" if record["result"] == "black" else "loss"
        game_marks.append({"source": record["source"], "chessy_color": color,
                           "absolute_result": record["result"], "white_result": white_result,
                           "black_result": black_result, "chessy_result": mark})

    report = {"format": 2, "paradigm": "tempo_pe_v1", "pe_depth": int(getattr(args, "pe_depth", 4)),
              "pe_repeat_cost": int(getattr(args, "pe_repeat_cost", 32)), "prefix_length": args.length,
              "games": len(all_records), "new_games": new_count,
              "replayed_losses": len(jobs), "results": dict(counts),
              "chessy_results": dict(chessy_counts), "game_marks": game_marks,
              "analyzed_loss_games": analyzed_losses,
              "stable_prefixes": len(stable), "candidate_prefixes": len(candidates),
              "perhaps_prefixes": len(perhaps),
              "min_losses": args.min_losses, "min_positive": args.min_positive,
              "premise_definitions": {
                  "KING_UNSAFE": "played move allows forced mate against the mover in worst-case Piece Economy search",
                  "BAD_TEMPO": "negative IC/hold-area delta (diagnostic only; not the forest's hard gate)",
                  "BAD_EXCHANGE": "capture with negative immediate material net and no AL acceptance",
                  "BAD_SUPPORT": "LOOSE plus HANG, or negative mutual-support delta with a material threat"},
              "outcome_metadata": "@chessy=white|black identifies Chessy's side; untagged legacy records use the losing side of the absolute 1-0/0-1 result",
              "games_detail": report_rows}
    atomic_json(root / "reports" / "learning.json", report)
    print(f"forest: {len(all_records)} games ({counts['white']} white wins, {counts['black']} black wins, {counts['draw']} draws); {new_count} new")
    print(f"forest: replayed {len(jobs)} loss games; {analyzed_losses} loss-derived prefixes at length {args.length}; {len(stable)} stable, {len(candidates)} candidates")
    print(f"forest: {len(perhaps)} perhaps prefixes kept in {root / 'perhaps' / 'prefixes.json'}")
    print(f"forest: wrote {root / 'prefixes' / 'stable.json'}")
    print(f"forest: wrote C runtime index {runtime_index} (stable won > stable draw > perhaps won > perhaps draw)")
    return 0


def show(args):
    root = Path(args.forest).resolve()
    for name in ("stable", "candidates", "perhaps"):
        path = (root / "perhaps" / "prefixes.json" if name == "perhaps"
                else root / "prefixes" / f"{name}.json")
        data = json.loads(path.read_text(encoding="utf-8")) if path.exists() else {"prefixes": []}
        if name == "perhaps":
            items = sorted(data.get("prefixes", []),
                           key=lambda x: (x["side"], 0 if x["result"] == "win" else 1,
                                          " ".join(x["moves"])))
        else:
            items = sorted(data.get("prefixes", []),
                           key=lambda x: (x["loss_support"], x["positive_validation"]), reverse=True)
        print(f"{name}: {len(items)}")
        shown = items if args.all else items[:args.limit]
        for item in shown:
            if name == "perhaps":
                print(f"  side={item['side']} result={item['result']} seen={item['observations']} "
                      f"length={item['length']} {' '.join(item['moves'])}")
            else:
                print(f"  side={item['side']} n={item['loss_support']} positive={item['positive_validation']}  {' '.join(item['moves'])}")
        if len(shown) < len(items):
            print(f"  ... {len(items) - len(shown)} more (use --all)")
    return 0


def main():
    parser = argparse.ArgumentParser(description="Chessy lightweight prefix learner")
    parser.add_argument("--forest", default=str(Path(__file__).resolve().parent / "forest"),
                        help="forest data directory (default: beside forest.py)")
    sub = parser.add_subparsers(dest="command", required=True)
    p = sub.add_parser("learn", help="replay recorded losses and grow prefix candidates")
    p.add_argument("inputs", nargs="+", help=".game/.games files or recording directories")
    p.add_argument("--engine", default=str(Path(__file__).resolve().parent / "chessy"),
                   help="Chessy executable (default: beside forest.py)")
    p.add_argument("--length", type=int, default=16, help="target prefix length in plies")
    p.add_argument("--pe-depth", type=int, default=4, help="worst-case Piece Economy search depth per recorded move")
    p.add_argument("--pe-repeat-cost", type=int, default=32, help="repeated-piece move penalty in centipawns")
    p.add_argument("--min-losses", type=int, default=2, help="loss observations required")
    p.add_argument("--min-positive", type=int, default=1, help="matching win/draw validations required")
    p.add_argument("--reset", action="store_true", help="discard cached observations and rebuild from inputs")
    p.set_defaults(func=learn)
    p = sub.add_parser("add", help="append recorded games to the perhaps prefixes as-is")
    p.add_argument("games", metavar="game", nargs="+",
                   help=".game file written after a finished game, or a .pgn file (via pgn-extract)")
    p.add_argument("--chessy-name", default="chessy",
                   help="White/Black PGN tag that marks the side Chessy played (default: chessy)")
    p.set_defaults(func=add)
    p = sub.add_parser("show", help="show stable and candidate prefixes")
    p.add_argument("--limit", type=int, default=20, help="entries per category (default: 20)")
    p.add_argument("--all", action="store_true", help="show every prefix")
    p.set_defaults(func=show)
    args = parser.parse_args()
    if args.command == "learn" and (args.length < 1 or args.min_losses < 1 or args.min_positive < 1
                                     or args.pe_depth < 1 or args.pe_repeat_cost < 1):
        parser.error("length, min-losses, min-positive, pe-depth and pe-repeat-cost must be positive")
    if args.command == "show" and args.limit < 1:
        parser.error("show --limit must be positive")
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
