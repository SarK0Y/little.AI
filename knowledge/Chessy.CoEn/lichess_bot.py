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
REPORT_RE = re.compile(r"^info string Chessy atoms=(\S+)(?: masked=(\S+))? gain=(-?\d+) loss=(-?\d+) net=(-?\d+)(?: fatal_loss=(-?\d+))?\s*$")
PREFIX_STORE_LOCK = threading.Lock()
FOREST_LOCK = threading.Lock()
# Losing-prefix replay is disabled: growing the stored line by one ply after
# every loss made the bot replay Chessy's own recorded losing openings, and the
# engine's EXACT_PREFIX instinct outranks the search, so every game repeated
# the same doomed line one ply deeper. Flip to True to restore that loop.
LOSING_PREFIX_REPLAY = False


def prefix_store_path():
    return os.path.abspath(os.path.expanduser(os.environ.get(
        "CHESSY_PREFIX_STORE",
        os.path.join(os.path.dirname(__file__), "kaa", "opponent-prefixes.json"),
    )))


def load_opponent_prefix(path, color):
    with PREFIX_STORE_LOCK:
        try:
            with open(path, encoding="utf-8") as store:
                prefixes = json.load(store)
        except FileNotFoundError:
            return []
    return prefixes.get(color, [])


def load_prefix_for_color(path, chessy_color):
    """Load only the prefix explicitly stored for Chessy's playing color.

    A move sequence is a chronological game line, not a color-neutral
    opening recipe. Swapping plies and flipping ranks can reverse captures
    and produce illegal moves, so the opposite color is never borrowed.
    """
    if chessy_color not in ("white", "black"):
        raise ValueError("invalid Chessy color: {!r}".format(chessy_color))
    return load_opponent_prefix(path, chessy_color), chessy_color, False


def selected_prefix_color(chessy_color):
    return chessy_color


def start_game_engine(engine_path, engine_args, recording_dir, prefix_path, game_id, chessy_color):
    """Start a fresh engine with this color's saved line, if any."""
    if not LOSING_PREFIX_REPLAY:
        print("{}: losing-prefix replay disabled; using instincts".format(game_id), file=sys.stderr)
        return UciEngine(engine_path, recording_dir, game_id, None, engine_args, chessy_color)
    prefix, source_color, _translated = load_prefix_for_color(prefix_path, chessy_color)
    if prefix:
        print("{}: loaded {} prefix from {} ({} plies)".format(
            game_id, source_color, prefix_path, len(prefix)), file=sys.stderr)
    else:
        print("{}: no {} prefix in {}; using instincts".format(
            game_id, chessy_color, prefix_path), file=sys.stderr)
    return UciEngine(engine_path, recording_dir, game_id, prefix, engine_args, chessy_color)


def completed_result(state):
    """Map a finished Lichess game state to the recording result token."""
    status = state.get("status")
    if status in (None, "started", "aborted", "noStart"):
        return None
    winner = state.get("winner")
    if winner == "white":
        return "1-0"
    if winner == "black":
        return "0-1"
    # Finished games without a winner are draws (stalemate, repetition,
    # agreement, insufficient material, and other terminal draw statuses).
    return "1/2"


def write_completed_record(recording_dir, game_id, state, chessy_color):
    """Replace the engine's provisional '*' record with Lichess' final result."""
    result = completed_result(state)
    moves = state.get("moves", "").split()
    if not recording_dir or result is None or chessy_color not in ("white", "black"):
        return None
    if not moves or any(not MOVE_RE.fullmatch(move) for move in moves):
        return None
    safe_id = "".join(c for c in str(game_id) if c.isalnum() or c in "_-") or "game"
    os.makedirs(recording_dir, exist_ok=True)
    target = os.path.join(recording_dir, safe_id + ".game")
    temporary = target + ".{}.tmp".format(threading.get_ident())
    with open(temporary, "w", encoding="utf-8") as stream:
        stream.write("{} @chessy={} {}\n".format(result, chessy_color, " ".join(moves)))
    os.replace(temporary, target)
    return target


def add_game_to_perhaps(record_path):
    """Upsert the finished game into forest/perhaps SQLite shards as-is.

    Nothing is replayed, diagnosed or ranked after a game: the recorded line
    itself is the lesson, so the bridge only hands the record to forest.py.
    """
    if not record_path:
        return False
    script = os.path.join(os.path.dirname(os.path.abspath(__file__)), "forest.py")
    # Several Lichess games may finish concurrently. Serialize forest.py runs
    # so concurrent game threads never write the same shards at once.
    with FOREST_LOCK:
        proc = subprocess.run([sys.executable, script, "add", record_path],
                              cwd=os.path.dirname(script), text=True,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        if proc.stdout:
            print(proc.stdout.rstrip(), file=sys.stderr)
        if proc.returncode:
            print("forest: adding the game to perhaps failed: {}".format(proc.stderr.strip()), file=sys.stderr)
            return False
        return True


def game_was_lost(state, chessy_color):
    return (
        state.get("status") not in ("started", "aborted", "noStart")
        and state.get("winner") in ("white", "black")
        and state.get("winner") != chessy_color
    )


def first_capture_ply(moves):
    """Return the 1-based ply count of the first capture in a standard game."""
    board = {}
    for file_index, file_name in enumerate("abcdefgh"):
        board[file_name + "2"] = "P"
        board[file_name + "7"] = "p"
    for rank, pieces in (("1", "RNBQKBNR"), ("8", "rnbqkbnr")):
        for file_name, piece in zip("abcdefgh", pieces):
            board[file_name + rank] = piece

    ep_square = None
    for ply, move in enumerate(moves, 1):
        if not MOVE_RE.fullmatch(move):
            continue
        source, target = move[:2], move[2:4]
        piece = board.get(source)
        if piece is None:
            continue
        captured = board.get(target)
        is_ep = piece.lower() == "p" and source[0] != target[0] and captured is None and target == ep_square
        if captured is not None or is_ep:
            return ply

        board.pop(source, None)
        if is_ep:
            board.pop(target[0] + source[1], None)
        # Standard castling: the rook crosses the king to its adjacent square.
        if piece.lower() == "k" and abs(ord(target[0]) - ord(source[0])) == 2:
            if target[0] == "g":
                rook_from, rook_to = "h" + source[1], "f" + source[1]
            else:
                rook_from, rook_to = "a" + source[1], "d" + source[1]
            rook = board.pop(rook_from, None)
            if rook:
                board[rook_to] = rook
        if len(move) == 5:
            promoted = move[4].upper() if piece.isupper() else move[4].lower()
            board[target] = promoted
        else:
            board[target] = piece
        ep_square = None
        if piece.lower() == "p" and abs(int(target[1]) - int(source[1])) == 2:
            ep_square = source[0] + str((int(target[1]) + int(source[1])) // 2)
    return None


def grow_losing_prefix(path, color, moves, start_prefix_from=None):
    """Seed from half the first-capture ply (optionally capped), then grow by one."""
    if color not in ("white", "black") or not moves:
        return None
    with PREFIX_STORE_LOCK:
        try:
            with open(path, encoding="utf-8") as store:
                prefixes = json.load(store)
        except FileNotFoundError:
            prefixes = {}
        previous = prefixes.get(color, [])
        first_kill = first_capture_ply(moves)
        if previous:
            target_len = len(previous) + 1
        else:
            if first_kill is None:
                return None
            target_len = first_kill // 2
            if start_prefix_from is not None:
                target_len = min(target_len, start_prefix_from)
        effective = moves[:target_len]
        if not effective:
            return None
        prefixes[color] = effective
        os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
        temporary = "{}.{}.tmp".format(path, threading.get_ident())
        with open(temporary, "w", encoding="utf-8") as store:
            json.dump(prefixes, store, indent=2, sort_keys=True)
            store.write("\n")
        os.replace(temporary, path)
        return {"prefix": effective, "prefix_len": len(effective), "first_kill": first_kill,
                "previous_len": len(previous), "start_prefix_from": start_prefix_from}


def save_losing_prefix(path, color, moves):
    """Store an explicit prefix verbatim (also used by tests/tools)."""
    if color not in ("white", "black") or not moves:
        return False
    with PREFIX_STORE_LOCK:
        try:
            with open(path, encoding="utf-8") as store:
                prefixes = json.load(store)
        except FileNotFoundError:
            prefixes = {}
        prefixes[color] = list(moves)
        os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
        temporary = "{}.{}.tmp".format(path, threading.get_ident())
        with open(temporary, "w", encoding="utf-8") as store:
            json.dump(prefixes, store, indent=2, sort_keys=True)
            store.write("\n")
        os.replace(temporary, path)
        return True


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


def player_ids(player):
    if not isinstance(player, dict):
        return set()
    return {
        str(player[key]).lower()
        for key in ("id", "userId", "name")
        if player.get(key)
    }


def game_color(game_full, user_id):
    white_ids = player_ids(game_full.get("white"))
    black_ids = player_ids(game_full.get("black"))
    user_id = user_id.lower()
    if user_id in white_ids:
        return "white"
    elif user_id in black_ids:
        return "black"
    raise RuntimeError(
        "Lichess game stream does not identify this bot in either player slot "
        "(white fields: {}; black fields: {})".format(
            ", ".join(sorted(game_full["white"])) if isinstance(game_full.get("white"), dict) else type(game_full.get("white")).__name__,
            ", ".join(sorted(game_full["black"])) if isinstance(game_full.get("black"), dict) else type(game_full.get("black")).__name__,
        )
    )


class UciEngine:
    def __init__(self, path, recording_dir=None, game_id=None, opponent_prefix=None, engine_args=None, chessy_color=None):
        requested_path = os.path.expanduser(path)
        if os.path.dirname(requested_path):
            engine_path = os.path.abspath(requested_path)
        else:
            engine_path = shutil.which(requested_path) or os.path.abspath(requested_path)
        engine_path = os.path.realpath(engine_path)
        engine_dir = os.path.dirname(engine_path)
        env = os.environ.copy()
        env.pop("CHESSY_OPPONENT_PREFIX", None)
        if opponent_prefix:
            env["CHESSY_OPPONENT_PREFIX"] = " ".join(opponent_prefix)
        if chessy_color in ("white", "black"):
            env["CHESSY_GAME_COLOR"] = chessy_color
        # Point the engine at the project's SQLite perhaps shards even when
        # it runs with cwd set to its own directory.
        if "CHESSY_PERHAPS" not in env:
            env["CHESSY_PERHAPS"] = os.path.join(
                os.path.dirname(os.path.abspath(__file__)), "forest", "perhaps")
        args = [engine_path] + list(engine_args or [])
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
        self.last_report = None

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
        self.last_report = None
        self.send(position_command(moves))
        self.send("go")
        for line in self.process.stdout:
            fields = line.split()
            report_match = REPORT_RE.match(line.strip())
            if report_match:
                atoms, masked, gain, loss, net, fatal_loss = report_match.groups()
                self.last_report = {
                    "atoms": atoms.split(",") if atoms != "none" else [],
                    "masked": masked.split(",") if masked and masked != "none" else [],
                    "gain": int(gain), "loss": int(loss), "net": int(net),
                    "fatal_loss": int(fatal_loss) if fatal_loss is not None else None,
                }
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


def play_game(token, engine_path, engine_args, recording_dir, prefix_path, start_prefix_from, game_id, user_id):
    backoff = 1
    last_played_position = None
    engine = None
    chessy_color = None
    completed_state = None
    try:
        while True:
            try:
                with api_request(token, "/api/bot/game/stream/" + game_id) as response:
                    backoff = 1
                    white = None
                    for event in read_events(response):
                        if event.get("type") == "gameFull":
                            chessy_color = game_color(event, user_id)
                            white = chessy_color == "white"
                            state = event.get("state", {})
                        elif event.get("type") == "gameState":
                            state = event
                        else:
                            continue
                        if state.get("status") != "started":
                            if completed_result(state) is not None:
                                completed_state = dict(state)
                            moves = state.get("moves", "").split()
                            if moves and chessy_color and game_was_lost(state, chessy_color):
                                if LOSING_PREFIX_REPLAY:
                                    growth = grow_losing_prefix(prefix_path, chessy_color, moves, start_prefix_from)
                                    if growth is not None:
                                        if growth["previous_len"]:
                                            basis = "{} + 1".format(growth["previous_len"])
                                        else:
                                            basis = "floor({} / 2)".format(growth["first_kill"])
                                            if start_prefix_from is not None:
                                                basis = "min({}, {})".format(basis, start_prefix_from)
                                        print("{}: grew {} prefix in {} to {} plies ({})".format(
                                            game_id, chessy_color, prefix_path, growth["prefix_len"], basis),
                                            file=sys.stderr)
                                    else:
                                        print("{}: {} loss left prefix unchanged (no initial capture/prefix)".format(
                                            game_id, chessy_color), file=sys.stderr)
                            return
                        if engine is None and chessy_color:
                            # play_game owns one engine per game; read the store here,
                            # not at bot startup, so changes made by the previous game
                            # are picked up by the next one.
                            engine = start_game_engine(
                                engine_path, engine_args, recording_dir, prefix_path, game_id, chessy_color
                            )
                        moves = state.get("moves", "")
                        if engine is None or white is None or not our_turn(state, white) or moves == last_played_position:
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
                        if engine.last_report is not None:
                            report = engine.last_report
                            print("  atoms: {}".format(", ".join(report["atoms"]) or "none"), file=sys.stderr)
                            if report.get("masked"):
                                print("  masked: {}".format(", ".join(report["masked"])), file=sys.stderr)
                            print("  gain: {}  loss: {}  net: {:+d}".format(
                                report["gain"], report["loss"], report["net"]), file=sys.stderr)
                            if report["fatal_loss"] is not None:
                                print("  fatal_loss: {}".format(report["fatal_loss"]), file=sys.stderr)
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
    finally:
        try:
            if engine is not None:
                engine.close()
        finally:
            # Engine shutdown may append a provisional '*' result. Replace it
            # with Lichess' authoritative outcome, even if engine shutdown fails.
            if completed_state is not None and chessy_color and recording_dir:
                try:
                    record = write_completed_record(recording_dir, game_id, completed_state, chessy_color)
                    if record:
                        print("{}: recorded authoritative result {}".format(
                            game_id, completed_result(completed_state)), file=sys.stderr)
                        # No learning after a game: the record itself is
                        # added to forest/perhaps as-is.
                        add_game_to_perhaps(record)
                except OSError as error:
                    print("{}: cannot finalize forest recording: {}".format(game_id, error), file=sys.stderr)


def run(token, engine_path, engine_args=None, recording_dir=None, prefix_path=None, start_prefix_from=None):
    prefix_path = prefix_path or prefix_store_path()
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
                                    play_game(token, engine_path, engine_args or [], recording_dir, prefix_path, start_prefix_from, current_game, user_id)
                                except (OSError, RuntimeError, urllib.error.URLError, json.JSONDecodeError) as error:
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


def parse_wall_kick_value(text):
    """Parse the --wall-kick rank threshold: a non-negative integer."""
    try:
        value = int(text)
    except (TypeError, ValueError) as error:
        raise ValueError("--wall-kick requires a non-negative integer rank") from error
    if value < 0:
        raise ValueError("--wall-kick requires a non-negative integer rank")
    return value


def engine_supports_wall_kick(engine_path):
    """True when the engine binary accepts --wall-kick.

    Chessy prints its usage and exits when it meets a flag it does not know, so
    a probe run is the reliable check.  The probe asks for a mode that finishes
    immediately, so it never starts a UCI session or reads a forest archive.
    """
    try:
        completed = subprocess.run(
            [engine_path, "--wall-kick", "50", "explain", "8/8/8/8/8/8/8/K6k w - - 0 1"],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, timeout=30,
        )
    except (OSError, subprocess.SubprocessError):
        return False
    text = (completed.stderr or "") + (completed.stdout or "")
    return completed.returncode == 0 and "usage: chessy" not in text


def normalize_wall_kick_args(engine_args, wall_kick, engine_path=None):
    """Forward the wrapper's --wall-kick to the engine in one canonical form.

    The wrapper accepts both ``--wall-kick 50`` and ``--wall-kick=50``; the
    engine is handed the canonical ``--wall-kick 50`` pair once, so the rank
    threshold is never lost or duplicated when other engine flags follow it.
    A Chessy build that does not know the flag would print its usage and exit,
    so the option is dropped for such a binary instead of breaking every game.
    """
    result = []
    skip = False
    for index, arg in enumerate(engine_args):
        if skip:
            skip = False
            continue
        if arg == "--wall-kick":
            skip = True
            continue
        if arg.startswith("--wall-kick="):
            continue
        result.append(arg)
    if engine_path is not None and not engine_supports_wall_kick(engine_path):
        print("lichess_bot: {} does not support --wall-kick; dropping it".format(engine_path),
              file=sys.stderr)
        return result
    result.extend(["--wall-kick", str(wall_kick)])
    return result


def parse_bot_args(args):
    """Separate bridge options from the engine path and opaque engine argv.

    Once an engine option is encountered, every following non-bridge token is
    forwarded verbatim too, so flags with separate values (for example
    ``--some-flag 12``) are not mistaken for an engine path.
    """
    recording_dir = None
    prefix_path = prefix_store_path()
    start_prefix_from = None
    wall_kick = None
    engine_path = "./chessy"
    engine_path_set = False
    engine_options_started = False
    engine_args = []
    i = 0
    while i < len(args):
        arg = args[i]
        if arg == "-recording":
            if i + 1 >= len(args):
                raise ValueError("-recording requires a directory")
            recording_dir = os.path.abspath(os.path.expanduser(args[i + 1]))
            i += 2
        elif arg.startswith("-recording="):
            recording_dir = os.path.abspath(os.path.expanduser(arg.split("=", 1)[1]))
            i += 1
        elif arg == "-prefix-store":
            if i + 1 >= len(args):
                raise ValueError("-prefix-store requires a file path")
            prefix_path = os.path.abspath(os.path.expanduser(args[i + 1]))
            i += 2
        elif arg.startswith("-prefix-store="):
            prefix_path = os.path.abspath(os.path.expanduser(arg.split("=", 1)[1]))
            i += 1
        elif arg == "-start-prefix-from":
            if i + 1 >= len(args):
                raise ValueError("-start-prefix-from requires a positive ply count")
            try:
                start_prefix_from = int(args[i + 1])
            except ValueError as error:
                raise ValueError("-start-prefix-from requires a positive ply count") from error
            if start_prefix_from < 1:
                raise ValueError("-start-prefix-from requires a positive ply count")
            i += 2
        elif arg.startswith("-start-prefix-from="):
            try:
                start_prefix_from = int(arg.split("=", 1)[1])
            except ValueError as error:
                raise ValueError("-start-prefix-from requires a positive ply count") from error
            if start_prefix_from < 1:
                raise ValueError("-start-prefix-from requires a positive ply count")
            i += 1
        elif arg == "--wall-kick":
            if i + 1 >= len(args):
                raise ValueError("--wall-kick requires a non-negative integer rank")
            wall_kick = parse_wall_kick_value(args[i + 1])
            i += 2
        elif arg.startswith("--wall-kick="):
            wall_kick = parse_wall_kick_value(arg.split("=", 1)[1])
            i += 1
        elif arg == "--":
            engine_options_started = True
            engine_args.extend(args[i + 1:])
            break
        elif not engine_path_set and not engine_options_started and not arg.startswith("-"):
            engine_path = arg
            engine_path_set = True
            i += 1
        else:
            engine_options_started = True
            engine_args.append(arg)
            i += 1
    if wall_kick is not None:
        engine_args = normalize_wall_kick_args(engine_args, wall_kick, engine_path)
    return engine_path, engine_args, recording_dir, prefix_path, start_prefix_from


if __name__ == "__main__":
    try:
        engine_path, engine_args, recording_dir, prefix_path, start_prefix_from = parse_bot_args(sys.argv[1:])
    except ValueError as error:
        sys.exit(str(error))
    token = os.environ.get("LICHESS_TOKEN")
    if not token:
        sys.exit("Set LICHESS_TOKEN to a Lichess bot-play token.")
    run(token, engine_path, engine_args, recording_dir, prefix_path, start_prefix_from)
