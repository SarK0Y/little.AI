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
    tmp.write_text(json.dumps(data, indent=2, sort_keys=True) + "\n", encoding="utf-8")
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
                item["perhaps_length"] = 0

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

    # Positive games also get a cheap one-ply quality pass. Their prefixes
    # are kept separately in forest/perhaps and never promoted automatically
    # into the trusted runtime index.
    perhaps_jobs = [r for r in all_records
                    if positive_sides_for(r) and r["moves"]
                    and r.get("perhaps_length") != args.length]
    replay_jobs = jobs + [r for r in perhaps_jobs if r not in jobs]
    try:
        all_rows = diagnose_many(engine, [r["moves"][:args.length] for r in replay_jobs],
                                 getattr(args, "pe_depth", 4), getattr(args, "pe_repeat_cost", 32))
    except RuntimeError as exc:
        print(f"forest: batch replay failed: {exc}", file=sys.stderr)
        return 1

    rows_by_id = {record["id"]: rows for record, rows in zip(replay_jobs, all_rows)}
    for record in jobs:
        rows = rows_by_id[record["id"]]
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

    for record in perhaps_jobs:
        rows = rows_by_id[record["id"]]
        quality = {}
        if rows:
            for side in positive_sides_for(record):
                own = [row for row in rows if row["side"] == side]
                quality[side] = {
                    # Transparent one-ply proxies, not a deep-search position
                    # score: higher net/IC is better; lower material risk and
                    # fewer broken support links are better.
                    "pe_floor": min((row.get("pe_worst", 0) for row in own), default=0),
                    "pe_total": sum(row.get("pe_worst", 0) for row in own),
                    "pe_repeat_cost": sum(row.get("pe_repeat_cost", 0) for row in own),
                    "net": sum(row["net"] for row in own),
                    "ic_delta": sum(row["ic_delta"] for row in own),
                    "material_risk": sum(max(0, row["loss"]) for row in own),
                    "support_broken": sum(max(0, row["ms_broken"]) for row in own),
                    "support_delta": sum(row["ms_delta"] for row in own),
                }
        record["perhaps_length"] = args.length
        record["perhaps_quality"] = quality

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

    # Keep every distinct positive prefix in a separate, deliberately
    # untrusted pool. Wins and draws remain separate source tiers; within
    # the same side/result/move prefix, the better one-ply quality replaces
    # the older variant. A later inferior result cannot overwrite it.
    perhaps_by_key = {}
    for record in all_records:
        if not record["moves"]:
            continue
        for side in positive_sides_for(record):
            quality = record.get("perhaps_quality", {}).get(side)
            if not quality:
                continue
            result = "draw" if record["result"] == "draw" else "win"
            rank = (quality["pe_floor"], quality["pe_total"],
                    -quality["pe_repeat_cost"], quality["net"],
                    quality["ic_delta"], -quality["material_risk"],
                    -quality["support_broken"], quality["support_delta"])
            moves = record["moves"][:args.length]
            key = (side, result, " ".join(moves))
            previous = perhaps_by_key.get(key)
            observations = 1 if previous is None else previous["observations"] + 1
            entry = {"side": side, "moves": moves, "length": len(moves),
                     "result": result, "quality": quality, "rank": list(rank),
                     "source": record["source"], "game_id": record["id"],
                     "observations": observations}
            if previous is None or tuple(rank) > tuple(previous["rank"]):
                entry["replaced"] = previous is not None
                perhaps_by_key[key] = entry
            else:
                previous["observations"] = observations

    perhaps = sorted(perhaps_by_key.values(),
                     key=lambda x: (x["side"], 0 if x["result"] == "win" else 1,
                                    " ".join(x["moves"])))

    # Persist the replay cache first. Future calls only analyze newly seen games
    # (or all losses when the requested prefix length changes).
    atomic_json(observations_path, {"format": 2, "paradigm": "tempo_pe_v1",
                                    "prefix_length": args.length,
                                    "games": sorted(all_records, key=lambda x: x["id"])})
    atomic_json(root / "prefixes" / "stable.json", {
        "format": 2, "paradigm": "tempo_pe_v1", "prefix_length": args.length, "prefixes": stable})
    atomic_json(root / "prefixes" / "candidates.json", {
        "format": 2, "paradigm": "tempo_pe_v1", "prefix_length": args.length, "prefixes": candidates})
    atomic_json(root / "perhaps" / "prefixes.json", {
        "format": 2, "paradigm": "tempo_pe_v1", "prefix_length": args.length,
        "description": "Promising prefixes scored with king safety, worst-case tempo/piece economy, then net material loss.",
        "ranking": ["wins and draws are separate tiers", "higher worst-case Piece Economy floor",
                    "higher total worst-case Piece Economy score", "lower repeated-piece move cost",
                    "higher net", "higher IC delta", "lower material risk",
                    "fewer broken support links", "higher support delta"],
        "prefixes": perhaps})

    # Compact runtime index consumed directly by the C engine. Each row is:
    # category side confidence UCI-moves...; the engine indexes each legal
    # next move and applies the requested four-level source priority.
    runtime_index = root / "prefixes" / "stable.tsv"
    runtime_index.parent.mkdir(parents=True, exist_ok=True)
    tmp_index = runtime_index.with_suffix(runtime_index.suffix + ".tmp")
    with tmp_index.open("w", encoding="utf-8") as stream:
        stream.write(f"# Chessy prefix runtime index v3; paradigm=tempo_pe_v1; length={args.length}; priority=stable_won,stable_draw,perhaps_won,perhaps_draw\n")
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
    print(f"forest: {len(perhaps)} positive prefixes kept in {root / 'perhaps' / 'prefixes.json'}")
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
                           key=lambda x: tuple(x.get("rank", [])), reverse=True)
        else:
            items = sorted(data.get("prefixes", []),
                           key=lambda x: (x["loss_support"], x["positive_validation"]), reverse=True)
        print(f"{name}: {len(items)}")
        shown = items if args.all else items[:args.limit]
        for item in shown:
            if name == "perhaps":
                quality = item["quality"]
                print(f"  side={item['side']} result={item['result']} seen={item['observations']} "
                      f"pe-floor={quality['pe_floor']} pe-total={quality['pe_total']} "
                      f"repeat-cost={quality['pe_repeat_cost']} net={quality['net']} ic={quality['ic_delta']} "
                      f"material-risk={quality['material_risk']} support-breaks={quality['support_broken']} "
                      f"{' '.join(item['moves'])}")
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
