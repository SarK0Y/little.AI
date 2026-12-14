#!/usr/bin/env python3
"""Play standard-chess Lichess bot games with a UCI-compatible engine."""

import concurrent.futures
import json
import os
import re
import shutil
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.request

API = "https://lichess.org"
MOVE_RE = re.compile(r"[a-h][1-8][a-h][1-8][qrbn]?\Z")


def api_request(token, path, method="GET", timeout=90):
    request = urllib.request.Request(
        API + path,
        data=b"" if method == "POST" else None,
        headers={
            "Authorization": "Bearer " + token,
            "User-Agent": "Chessy.CoEn Lichess bot",
            "Accept": "application/x-ndjson",
        },
        method=method,
    )
    return urllib.request.urlopen(request, timeout=timeout)


def read_events(response):
    for raw_line in response:
        line = raw_line.decode("utf-8").strip()
        if not line:
            continue
        try:
            yield json.loads(line)
        except json.JSONDecodeError:
            print("Ignoring malformed Lichess event", file=sys.stderr)


def position_command(moves):
    return "position startpos" + (" moves " + moves if moves else "")


def our_turn(state, white):
    ply = len(state.get("moves", "").split())
    return state.get("status") == "started" and ply % 2 == (0 if white else 1)


class UciEngine:
    def __init__(self, path, recording_dir=None, game_id=None):
        requested_path = os.path.expanduser(path)
        if os.path.dirname(requested_path):
            engine_path = os.path.abspath(requested_path)
        else:
            engine_path = shutil.which(requested_path) or os.path.abspath(requested_path)
        engine_path = os.path.realpath(engine_path)
        engine_dir = os.path.dirname(engine_path)
        env = os.environ.copy()
        args = [engine_path]
        if recording_dir:
            recording_dir = os.path.abspath(os.path.expanduser(recording_dir))
            os.makedirs(recording_dir, exist_ok=True)
            env["CHESSY_RECORDING_DIR"] = recording_dir
            if game_id:
                env["CHESSY_GAME_ID"] = game_id
            args.extend(["-recording", recording_dir])
        else:
            env["CHESSY_MEM"] = "none"
        self.process = subprocess.Popen(
            args,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            text=True,
            bufsize=1,
            env=env,
            cwd=engine_dir,
        )
        self.send("uci")
        self.read_until("uciok")
        self.send("isready")
        self.read_until("readyok")
        self.send("ucinewgame")

    def send(self, command):
        if self.process.poll() is not None:
            raise RuntimeError("Chessy engine exited unexpectedly")
        self.process.stdin.write(command + "\n")
        self.process.stdin.flush()

    def read_until(self, expected):
        for line in self.process.stdout:
            if line.strip() == expected:
                return
        raise RuntimeError("Chessy engine closed its output before " + expected)

    def best_move(self, moves):
        self.send(position_command(moves))
        self.send("go")
        for line in self.process.stdout:
            fields = line.split()
            if fields and fields[0] == "bestmove":
                move = fields[1] if len(fields) > 1 else ""
                if not MOVE_RE.fullmatch(move):
                    raise RuntimeError("Chessy returned an invalid move: " + repr(move))
                return move
        raise RuntimeError("Chessy engine closed its output before returning a move")

    def close(self):
        if self.process.poll() is None:
            self.send("quit")
            self.process.wait(timeout=5)

    def __enter__(self):
        return self

    def __exit__(self, _exc_type, _exc_value, _traceback):
        self.close()


def play_game(token, engine_path, recording_dir, game_id, user_id):
    backoff = 1
    last_played_position = None
    with UciEngine(engine_path, recording_dir, game_id) as engine:
        while True:
            try:
                with api_request(token, "/api/bot/game/stream/" + game_id) as response:
                    backoff = 1
                    white = None
                    for event in read_events(response):
                        if event.get("type") == "gameFull":
                            white = event.get("white", {}).get("id", "").lower() == user_id
                            state = event.get("state", {})
                        elif event.get("type") == "gameState":
                            state = event
                        else:
                            continue
                        if state.get("status") != "started":
                            return
                        moves = state.get("moves", "")
                        if white is None or not our_turn(state, white) or moves == last_played_position:
                            continue
                        move = engine.best_move(moves)
                        with api_request(
                            token,
                            "/api/bot/game/{}/move/{}".format(game_id, move),
                            method="POST",
                        ):
                            pass
                        last_played_position = moves
                        print("{}: {} ({})".format(game_id, move, "white" if white else "black"), file=sys.stderr)
                print("{}: game stream closed, reconnecting".format(game_id), file=sys.stderr)
            except urllib.error.HTTPError as error:
                if error.code in (401, 403, 404):
                    print("{}: stopping game stream (HTTP {})".format(game_id, error.code), file=sys.stderr)
                    return
                print("{}: game stream HTTP {}, reconnecting".format(game_id, error.code), file=sys.stderr)
            except urllib.error.URLError as error:
                print("{}: game stream error {}, reconnecting".format(game_id, error.reason), file=sys.stderr)
            time.sleep(backoff)
            backoff = min(backoff * 2, 30)


def run(token, engine_path, recording_dir=None):
    with api_request(token, "/api/account") as response:
        user_id = json.load(response)["id"].lower()
    print("Connected to Lichess as {}".format(user_id), file=sys.stderr)

    active_games = set()
    games_lock = threading.Lock()
    with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
        backoff = 1
        while True:
            try:
                with api_request(token, "/api/stream/event") as response:
                    backoff = 1
                    for event in read_events(response):
                        event_type = event.get("type")
                        if event_type == "challenge":
                            challenge = event.get("challenge", {})
                            challenge_id = challenge.get("id")
                            variant = challenge.get("variant", {}).get("key")
                            if variant != "standard":
                                print("Ignoring non-standard challenge {}".format(challenge_id), file=sys.stderr)
                                continue
                            try:
                                with api_request(
                                    token,
                                    "/api/challenge/{}/accept".format(challenge_id),
                                    method="POST",
                                ):
                                    pass
                                print("Accepted challenge {}".format(challenge_id), file=sys.stderr)
                            except urllib.error.HTTPError as error:
                                print("Could not accept challenge {} (HTTP {})".format(challenge_id, error.code), file=sys.stderr)
                        elif event_type == "gameStart":
                            game_id = event.get("game", {}).get("id")
                            if not game_id:
                                continue
                            with games_lock:
                                if game_id in active_games:
                                    continue
                                active_games.add(game_id)

                            def run_and_forget(current_game):
                                try:
                                    play_game(token, engine_path, recording_dir, current_game, user_id)
                                except (OSError, RuntimeError, urllib.error.URLError) as error:
                                    print("{}: {}".format(current_game, error), file=sys.stderr)
                                finally:
                                    with games_lock:
                                        active_games.discard(current_game)

                            pool.submit(run_and_forget, game_id)
            except urllib.error.HTTPError as error:
                if error.code in (401, 403):
                    raise RuntimeError("Lichess rejected the token (HTTP {})".format(error.code)) from error
                print("Lichess event stream HTTP {}, reconnecting".format(error.code), file=sys.stderr)
            except urllib.error.URLError as error:
                print("Lichess event stream error {}, reconnecting".format(error.reason), file=sys.stderr)
            time.sleep(backoff)
            backoff = min(backoff * 2, 30)


if __name__ == "__main__":
    args = sys.argv[1:]
    recording_dir = None
    engine_args = []
    i = 0
    while i < len(args):
        if args[i] == "-recording" and i + 1 < len(args):
            recording_dir = os.path.abspath(os.path.expanduser(args[i + 1]))
            i += 2
        elif args[i].startswith("-recording="):
            recording_dir = os.path.abspath(os.path.expanduser(args[i].split("=", 1)[1]))
            i += 1
        else:
            engine_args.append(args[i])
            i += 1
    if len(engine_args) > 1:
        sys.exit("Usage: LICHESS_TOKEN=... python3 lichess_bot.py [./chessy] [-recording /path/to/dir]")
    token = os.environ.get("LICHESS_TOKEN")
    if not token:
        sys.exit("Set LICHESS_TOKEN to a Lichess bot-play token.")
    run(token, engine_args[0] if engine_args else "./chessy", recording_dir)
