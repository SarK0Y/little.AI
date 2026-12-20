#!/usr/bin/env python3
"""Play a fixed UCI prefix against an opponent, alternating Chessy's color."""

import argparse
import hashlib
import json
import os
import shlex
import sys
import time

try:
    import chess
    import chess.engine
except ImportError:
    chess = None
    chess_engine = None


def parse_args():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("chessy", help="Chessy's UCI executable")
    parser.add_argument("opponent", help="opponent UCI command (quote commands with arguments)")
    parser.add_argument("games", type=int, help="games per prefix (or per continuation with --frontier)")
    parser.add_argument("--prefix", default="", help="space-separated UCI moves replayed before each game")
    parser.add_argument("--frontier", action="store_true", help="test every legal next move after the prefix")
    parser.add_argument("--seconds", type=float, default=0.1, help="thinking time per move (default: 0.1)")
    parser.add_argument("--max-plies", type=int, default=400, help="stop after this many plies (default: 400)")
    parser.add_argument("--output", default="kaa/prefix-trials.jsonl", help="append trial records here")
    parser.add_argument("--extend-prefix", action="store_true", help="extend a draw-stable frontier with its first lexicographic continuation")
    parser.add_argument("--max-prefix-plies", type=int, default=16, help="maximum prefix length when --extend-prefix is used (default: 16)")
    parser.add_argument("--crystallize", action="store_true", help="write observed results as unit-CNF atoms")
    parser.add_argument("--crystallize-output", default="kaa/prefix-atoms.cnf", help="DIMACS output for --crystallize")
    args = parser.parse_args()
    if chess is None:
        parser.error("prefix_trial.py requires python-chess (pip install chess)")
    if args.games < 1:
        parser.error("games must be positive")
    if args.frontier and (args.games < 2 or args.games % 2):
        parser.error("--frontier requires an even games count of at least 2 to test both colors")
    if args.seconds <= 0:
        parser.error("seconds must be positive")
    if args.max_plies < 1:
        parser.error("max-plies must be positive")
    if args.max_prefix_plies < 1:
        parser.error("max-prefix-plies must be positive")
    args.chessy_cmd = shlex.split(args.chessy)
    args.opponent_cmd = shlex.split(args.opponent)
    if not args.chessy_cmd or not args.opponent_cmd:
        parser.error("engine commands cannot be empty")
    args.prefix_moves = args.prefix.split()
    board = chess.Board()
    for move in args.prefix_moves:
        try:
            board.push_uci(move)
        except ValueError as exc:
            parser.error(f"illegal prefix move {move!r}: {exc}")
    return args


def prefix_atom_name(prefix_moves, candidate, result, termination, chessy_points=None):
    """Return a deterministic, CNF-safe name for one prefix observation."""
    tested = list(prefix_moves)
    if candidate:
        tested.append(candidate)
    key = " ".join(tested) or "start"
    digest = hashlib.sha256(key.encode("utf-8")).hexdigest()[:12]
    if chessy_points == 0.5 or (result == "1/2-1/2" and termination != "ply_limit"):
        outcome = "DRAW"
    elif chessy_points == 1.0:
        outcome = "WIN"
    elif chessy_points == 0.0:
        outcome = "LOSS"
    elif result == "1-0" or result == "0-1":
        outcome = "DECIDED"
    else:
        outcome = "UNFINISHED"
    return "PFX_%s_%s" % (digest, outcome)


def crystallize_records(records, output_path):
    """Crystallize observations into unit clauses; one clause is one CNF atom."""
    atoms = {}
    clauses = []
    for record in records:
        name = prefix_atom_name(
            record["prefix"],
            record["candidate"],
            record["result"],
            record["termination"],
            record.get("chessy_points"),
        )
        if name not in atoms:
            atoms[name] = len(atoms) + 1
        literal = atoms[name]
        clauses.append(literal)

    os.makedirs(os.path.dirname(output_path) or ".", exist_ok=True)
    unique_clauses = sorted(set(clauses), key=lambda literal: abs(literal))
    comments = {variable: name for name, variable in atoms.items()}
    with open(output_path, "w", encoding="utf-8") as cnf:
        cnf.write("c prefix observations crystallized into CNF atoms\n")
        for variable in sorted(comments):
            cnf.write("c atom %d %s\n" % (variable, comments[variable]))
        cnf.write("p cnf %d %d\n" % (len(atoms), len(unique_clauses)))
        for literal in unique_clauses:
            cnf.write("%d 0\n" % literal)
    return len(atoms), len(unique_clauses)


def candidate_is_draw_stable(records):
    """A continuation is stable only for actual, completed draws."""
    return bool(records) and all(
        record["result"] == "1/2-1/2" and record["termination"] != "ply_limit"
        for record in records
    )


def play_one(args, game_number, prefix_moves, candidate, scores):
    chessy_white = game_number % 2 == 0
    env = os.environ.copy()
    env.setdefault("CHESSY_MEM", "kaa/prefix-games.log")
    env["CHESSY_SEED"] = str(game_number + 1)
    board = chess.Board()
    for move in prefix_moves:
        board.push_uci(move)

    chessy = opponent = None
    try:
        chessy = chess.engine.SimpleEngine.popen_uci(args.chessy_cmd, env=env)
        opponent = chess.engine.SimpleEngine.popen_uci(args.opponent_cmd)
        while not board.is_game_over(claim_draw=True) and board.ply() < args.max_plies:
            is_chessy_turn = (board.turn == chess.WHITE) == chessy_white
            engine = chessy if is_chessy_turn else opponent
            result = engine.play(board, chess.engine.Limit(time=args.seconds))
            if result.move not in board.legal_moves:
                raise RuntimeError(f"engine returned illegal move {result.move}")
            board.push(result.move)
    finally:
        if opponent is not None:
            opponent.quit()
        if chessy is not None:
            chessy.quit()

    outcome = board.outcome(claim_draw=True)
    if outcome is None:
        result, termination, chessy_points = "*", "ply_limit", None
    else:
        result = board.result(claim_draw=True)
        termination = outcome.termination.name.lower()
        if result == "1/2-1/2":
            chessy_points = 0.5
        else:
            chessy_won = (result == "1-0") == chessy_white
            chessy_points = 1.0 if chessy_won else 0.0
            scores["wins" if chessy_won else "losses"] += 1
        if result == "1/2-1/2":
            scores["draws"] += 1

    return {
        "game": game_number + 1,
        "opponent": args.opponent,
        "chessy_color": "white" if chessy_white else "black",
        "prefix": args.prefix_moves,
        "candidate": candidate,
        "tested_prefix": prefix_moves,
        "result": result,
        "chessy_points": chessy_points,
        "termination": termination,
        "plies": board.ply(),
        "moves": [move.uci() for move in board.move_stack],
        "final_fen": board.fen(),
    }


def main():
    args = parse_args()
    os.makedirs(os.path.dirname(args.output) or ".", exist_ok=True)
    totals = {"wins": 0, "draws": 0, "losses": 0}
    all_records = []
    started = time.monotonic()
    game_number = 0

    with open(args.output, "a", encoding="utf-8") as records:
        while True:
            frontier = chess.Board()
            for move in args.prefix_moves:
                frontier.push_uci(move)
            if args.frontier:
                if frontier.is_game_over(claim_draw=True):
                    print("frontier: terminal position; prefix not extended")
                    break
                candidates = sorted(move.uci() for move in frontier.legal_moves)
            else:
                candidates = [None]

            candidate_records = {}
            for candidate in candidates:
                tested_prefix = args.prefix_moves + ([candidate] if candidate else [])
                candidate_trials = []
                group = {"wins": 0, "draws": 0, "losses": 0}
                for _ in range(args.games):
                    trial = play_one(args, game_number, tested_prefix, candidate, group)
                    game_number += 1
                    candidate_trials.append(trial)
                    all_records.append(trial)
                    if trial["chessy_points"] == 1.0:
                        totals["wins"] += 1
                    elif trial["chessy_points"] == 0.0:
                        totals["losses"] += 1
                    elif trial["chessy_points"] == 0.5:
                        totals["draws"] += 1
                    records.write(json.dumps(trial, sort_keys=True) + "\n")
                    records.flush()
                    print(
                        f"game {trial['game']}: Chessy {trial['chessy_color']}, "
                        f"result {trial['result']} ({trial['termination']}), "
                        f"{trial['plies']} plies; tested prefix: "
                        f"{' '.join(tested_prefix) or '(startpos)'}",
                        flush=True,
                    )
                candidate_records[candidate] = candidate_trials
                print(
                    f"frontier move {candidate or '(fixed prefix)'}: "
                    f"+{group['wins']} ={group['draws']} -{group['losses']}",
                    flush=True,
                )

            if not args.frontier:
                break

            stable = all(candidate_is_draw_stable(candidate_records[c]) for c in candidates)
            state = "empirically draw-stable for both colors" if stable else "not draw-stable yet"
            print(f"frontier: tested {len(candidates)} legal continuations; {state}")
            if not args.extend_prefix or not stable:
                break
            if len(args.prefix_moves) >= args.max_prefix_plies:
                print("frontier: maximum prefix length reached")
                break
            next_move = candidates[0]
            args.prefix_moves.append(next_move)
            print("frontier: extending prefix with %s" % next_move)

    if args.crystallize:
        atom_count, clause_count = crystallize_records(all_records, args.crystallize_output)
        print("crystallized: %d atoms, %d unit clauses; file: %s" % (
            atom_count, clause_count, args.crystallize_output
        ))
    print(
        f"total: +{totals['wins']} ={totals['draws']} -{totals['losses']}; "
        f"records: {args.output}; elapsed: {time.monotonic() - started:.1f}s"
    )


if __name__ == "__main__":
    main()
