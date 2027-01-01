import os
import subprocess
import tempfile
import unittest
from pathlib import Path

from lichess_bot import parse_bot_args

WORKSPACE = Path(__file__).resolve().parent
ENGINE = WORKSPACE / "chessy"


def log_env(extra=None):
    env = os.environ.copy()
    for key in ("CHESSY_GAME_ID", "CHESSY_GAME_COLOR", "CHESSY_OPPONENT_PREFIX", "CHESSY_POLICY"):
        env.pop(key, None)
    env.update({
        "CHESSY_MEM": "none",
        "CHESSY_BOOK": "none",
        "CHESSY_KICK": "none",
        "CHESSY_PERHAPS": "none",
        "CHESSY_SEED": "0",
    })
    if extra:
        env.update(extra)
    return env


def run_chessy(args, uci_input=None, env=None):
    return subprocess.run(
        [str(ENGINE), *args],
        input=uci_input,
        cwd=str(WORKSPACE),
        env=env or log_env(),
        capture_output=True,
        text=True,
        timeout=60,
    )


def log_files(directory):
    return sorted(Path(directory).glob("*.log"))


class DecisionLogTests(unittest.TestCase):
    def temp_dir(self):
        tmp = tempfile.TemporaryDirectory(dir=WORKSPACE, prefix=".log-test-")
        self.addCleanup(tmp.cleanup)
        return Path(tmp.name)

    def assert_rich_log(self, text):
        for marker in (
            "Chessy.CoEn decision log #",
            "1. Position",
            "  board (uppercase = White, lowercase = Black):",
            "2. Engine configuration at decision time",
            "3. Decision path (live trace of choose_inner)",
            "4. Chosen move summary",
            "  CHOSEN MOVE: ",
            "5. LCM context and atom masks at root position",
            "  per-atom masks (index NAME:",
            "6. Chosen candidate in detail",
            "7. All ",
            "CoEn forced outputs (DPLL):",
            "rules that fired for it (antecedent -> derived output):",
            "active atoms (enabled, obs!=0):",
        ):
            self.assertIn(marker, text)
        trace_part = text.split("3. Decision path (live trace of choose_inner)\n", 1)[1].split(
            "4. Chosen move summary", 1
        )[0]
        trace_lines = [
            line for line in trace_part.splitlines() if line.strip() and not line.startswith("---")
        ]
        self.assertTrue(trace_lines, "section 3 trace is empty")
        self.assertTrue(any("path:" in l or "workable set:" in l for l in trace_lines), trace_lines)

    def test_uci_go_writes_one_log_per_decision_and_keeps_stdout_clean(self):
        base = self.temp_dir()
        logdir = base / "nested" / "decision-logs"  # does not exist yet
        proc = run_chessy(
            ["--no-fa", "-log", str(logdir)],
            uci_input=(
                "uci\n"
                "position startpos moves e2e4 e7e5\n"
                "go depth 4\n"
                "position startpos\n"
                "go depth 3\n"
                "quit\n"
            ),
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertEqual(proc.stderr, "")
        bestmoves = []
        for line in proc.stdout.splitlines():
            self.assertTrue(
                line.startswith(("id ", "uciok", "readyok", "info ", "bestmove")),
                "non-UCI output leaked to stdout: %r" % line,
            )
            self.assertNotIn("path:", line)
            if line.startswith("bestmove "):
                bestmoves.append(line.split()[1])
        self.assertEqual(len(bestmoves), 2)

        files = log_files(logdir)
        self.assertEqual(len(files), 2)
        self.assertEqual(list(logdir.glob("*.tmp")), [])
        self.assertEqual(list(logdir.glob(".*.tmp")), [])

        # Order by per-process sequence number inside the log: first is after 1. e4 e5, second at startpos.
        texts = sorted(
            (p.read_text() for p in files),
            key=lambda t: int(t.split("sequence in pid:    ")[1].splitlines()[0]),
        )
        for text, move in zip(texts, bestmoves):
            self.assert_rich_log(text)
            self.assertIn("  CHOSEN MOVE: %s\n" % move, text)
            self.assertEqual(text.count("<-- CHOSEN"), 1)
            self.assertIn("  moves from root:", text)

        self.assertIn("moves from root:  e2e4 e7e5", texts[0])
        self.assertIn("fullmove number:  2, side to move: white", texts[0])
        self.assertIn("moves from root:  (0 moves, at game root)", texts[1])
        self.assertIn("FEN before move:  rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1\n", texts[1])

        for text, move in zip(texts, bestmoves):
            nlegal = int(text.split("  legal move count: ")[1].splitlines()[0])
            # One detailed block in section 6 (for the chosen move) + one per legal candidate in section 7.
            self.assertEqual(text.count("    move="), nlegal + 1)
            self.assertEqual(text.count("    CoEn forced outputs (DPLL):"), nlegal + 1)
            self.assertEqual(text.count("  rules that fired for it"), nlegal + 1)
            self.assertEqual(text.count(" ----\n"), nlegal)
            # Every legal move appears in the section 1 legal-move list, and the chosen move is among them.
            legal_line = [l for l in text.splitlines() if l.startswith("  legal moves:")][0]
            listed = legal_line[len("  legal moves:"):].split()
            self.assertEqual(len(listed), nlegal)
            self.assertIn(move, listed)

        # Both chosen moves are legal and distinct here; FEN after differs from FEN before.
        for text in texts:
            fen_b = text.split("  FEN before move:  ")[1].splitlines()[0]
            fen_a = text.split("  FEN after move:     ")[1].splitlines()[0]
            self.assertNotEqual(fen_b, fen_a)
            self.assertEqual(len(fen_a.split()), 6)

        # index.tsv: header once, one row per decision, moves in order.
        tsv = (logdir / "index.tsv").read_text().splitlines()
        self.assertEqual(len(tsv), 3)
        self.assertTrue(tsv[0].startswith("epoch\tseq\tpid\tply\tmove\tms\tfen_before\tfen_after"))
        self.assertEqual([row.split("\t")[4] for row in tsv[1:]], bestmoves)

    def test_cli_bestmove_game_id_filename_and_preexisting_dir(self):
        logdir = self.temp_dir()  # already exists
        fen = "6k1/5ppp/8/8/8/8/5PPP/3Q2K1 w - - 0 1"
        proc = run_chessy(
            ["bestmove", fen, "-log", str(logdir), "--no-fa"],
            env=log_env({"CHESSY_GAME_ID": "game:42/xyz!"}),
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertEqual(len(proc.stdout.strip().splitlines()), 1)
        move = proc.stdout.strip()
        files = log_files(logdir)
        self.assertEqual(len(files), 1)
        name = files[0].name
        self.assertIn("game42xyz-", name)  # unsafe filename characters stripped
        self.assertTrue(name.endswith("-w-%s.log" % move), name)
        text = files[0].read_text()
        self.assert_rich_log(text)
        self.assertIn("caller:             cli:bestmove", text)
        self.assertIn("  CHOSEN MOVE: %s\n" % move, text)
        self.assertIn("  FEN before move:  %s\n" % fen, text)
        self.assertIn("game id:            game:42/xyz!", text)

        # Second independent process into the same directory: unique name, index header not duplicated.
        proc2 = run_chessy(["-log", str(logdir), "--no-fa", "bestmove", fen])
        self.assertEqual(proc2.returncode, 0, proc2.stderr)
        self.assertEqual(len(log_files(logdir)), 2)
        tsv = (logdir / "index.tsv").read_text().splitlines()
        self.assertEqual(len(tsv), 3)
        self.assertEqual(sum(1 for l in tsv if l.startswith("epoch\t")), 1)

    def test_no_legal_move_positions_still_log(self):
        for fen in (
            "7k/6Q1/6K1/8/8/8/8/8 b - - 0 1",  # checkmate
            "7k/5Q2/6K1/8/8/8/8/8 b - - 0 1",  # stalemate
        ):
            with self.subTest(fen=fen):
                logdir = self.temp_dir()
                proc = run_chessy(["bestmove", fen, "-log", str(logdir), "--no-fa"])
                self.assertEqual(proc.returncode, 0, proc.stderr)
                files = log_files(logdir)
                self.assertEqual(len(files), 1)
                text = files[0].read_text()
                self.assertIn("  legal move count: 0\n", text)
                self.assertIn("  CHOSEN MOVE: none\n", text)
                self.assertIn("7. All 0 root candidates", text)

    def test_why_with_log_logs_decision_and_keeps_explanation_on_stdout(self):
        logdir = self.temp_dir()
        fen = "r1bqkbnr/pppp1ppp/2n5/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 2 3"
        proc = run_chessy(["--no-fa", "-log", str(logdir), "why", fen])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertIn("3. engine plays:", proc.stdout)
        self.assertIn("4. why it looks like this to CoEn:", proc.stdout)
        files = log_files(logdir)
        self.assertEqual(len(files), 1)
        text = files[0].read_text()
        self.assert_rich_log(text)
        nlegal = int(text.split("  legal move count: ")[1].splitlines()[0])
        self.assertGreater(nlegal, 0)
        self.assertEqual(text.count(" ----\n"), nlegal)
        self.assertIn("caller:             cli:why", text)

    def test_search_and_fa_traces_go_to_log_not_stdout(self):
        # Brute-force depth-by-depth trace (needs --no-fa and CHESSY_POLICY=bf with small_set large enough).
        logdir = self.temp_dir()
        proc = run_chessy(
            ["--no-fa", "-log", str(logdir)],
            uci_input="position startpos moves e2e4 e7e5\ngo\nquit\n",
            env=log_env({"CHESSY_POLICY": "bf", "CHESSY_SMALL": "32", "CHESSY_NODES": "2000"}),
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        for line in proc.stdout.splitlines():
            self.assertTrue(line.startswith(("info ", "bestmove")), line)
        files = log_files(logdir)
        self.assertEqual(len(files), 1)
        text = files[0].read_text()
        self.assertIn("workable set:", text)
        self.assertIn("    depth 1:", text)
        self.assertIn("brute force over the workable moves", text)

        # Default racy-assaults (fa_move) trace also goes only to the log.
        logdir2 = self.temp_dir()
        proc2 = run_chessy(
            ["-log", str(logdir2)],
            uci_input="position startpos moves e2e4 e7e5\ngo\nquit\n",
            env=log_env({"CHESSY_POLICY": "bf", "CHESSY_SMALL": "32"}),
        )
        self.assertEqual(proc2.returncode, 0, proc2.stderr)
        self.assertNotIn("racy-assaults", proc2.stdout)
        self.assertNotIn("path:", proc2.stdout)
        files2 = log_files(logdir2)
        self.assertEqual(len(files2), 1)
        self.assertIn("    racy-assaults:", files2[0].read_text())

    def test_flag_errors_exit_2(self):
        base = self.temp_dir()
        plain_file = base / "not-a-dir"
        plain_file.write_text("x")
        for args in (
            ["-log"],
            ["-log", ""],
            ["-log", str(plain_file)],
            ["-log", str(plain_file / "child")],
        ):
            with self.subTest(args=args):
                proc = run_chessy(args, uci_input="quit\n")
                self.assertEqual(proc.returncode, 2)
                self.assertIn("-log", proc.stderr)
                self.assertNotIn("bestmove", proc.stdout)

    def test_compact_log_reports_kicked_variants_per_ply(self):
        from test_forest import write_perhaps_db

        base = self.temp_dir()
        db = write_perhaps_db(base / "k.db", [
            ("white", "win", 1, ["e2e4", "e7e5", "d1h5", "b8c6", "f1c4", "g8f6", "h5f7"]),
            ("black", "win", 1, ["e2e4", "e7e5", "g1f3", "b8c6", "f1b5", "a7a6", "b5a4", "g8f6", "e1g1", "f8e7"]),
        ])
        moves = "e2e4 e7e5 d1h5"   # b8c6 has kick rank 3 here

        def compact_text(extra_env, extra_args=()):
            cdir = base / ("c%d" % len(list(base.glob("c*"))))
            env = log_env({"CHESSY_PERHAPS": str(db), "CHESSY_KICK": ""})
            env.update(extra_env)
            proc = run_chessy(
                ["--no-fa", "-compact-log", str(cdir), *extra_args],
                uci_input="position startpos moves %s\ngo\nquit\n" % moves,
                env=env,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            files = list(cdir.glob("*.log"))
            self.assertEqual(len(files), 1)
            return files[0].read_text()

        text = compact_text({})
        self.assertIn(
            "kicked variants: 0/26 (kick_rank < kick_min 1.000), 1/26 (kick_rank < wall_kick 50.000); "
            "kick-listed: b8c6(3.000)\n",
            text,
        )
        text = compact_text({"CHESSY_KICK_MIN": "5"})
        self.assertIn(
            "kicked variants: 1/26 (kick_rank < kick_min 5.000), 1/26 (kick_rank < wall_kick 50.000); "
            "kick-listed: b8c6(3.000)\n",
            text,
        )
        text = compact_text({}, ["--wall-kick", "0"])
        self.assertIn("0/26 (kick_rank < wall_kick 0.000); kick-listed: b8c6(3.000)", text)

        # CHESSY_KICK=none turns kicks off: nothing is kicked or kick-listed.
        cdir = base / "c-none"
        proc = run_chessy(
            ["--no-fa", "-compact-log", str(cdir)],
            uci_input="position startpos moves %s\ngo\nquit\n" % moves,
            env=log_env({"CHESSY_PERHAPS": str(db), "CHESSY_KICK": "none"}),
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        text = next(cdir.glob("*.log")).read_text()
        self.assertIn(
            "kicked variants: 0/26 (kick_rank < kick_min 1.000), 0/26 (kick_rank < wall_kick 50.000); "
            "kick-listed: none\n",
            text,
        )

    def test_bot_forwards_log_flag_to_engine(self):
        engine_path, engine_args, recording_dir, _, _ = parse_bot_args(["-log", "./logs-dir"])
        self.assertEqual(engine_path, "./chessy")
        self.assertEqual(engine_args, ["-log", "./logs-dir"])
        self.assertIsNone(recording_dir)

        engine_path, engine_args, _, _, _ = parse_bot_args(["./chessy", "--depth", "4", "-log", "/x/y"])
        self.assertEqual(engine_path, "./chessy")
        self.assertEqual(engine_args, ["--depth", "4", "-log", "/x/y"])


if __name__ == "__main__":
    unittest.main()
