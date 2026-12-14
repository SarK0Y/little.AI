import os
import tempfile
import unittest
from unittest import mock

import lichess_bot


class OpponentPrefixTests(unittest.TestCase):
    def test_each_color_uses_its_own_prefix(self):
        self.assertEqual(lichess_bot.selected_prefix_color("black"), "black")
        self.assertEqual(lichess_bot.selected_prefix_color("white"), "white")

    def test_black_uses_its_own_prefix_without_translation(self):
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "prefixes.json")
            white = ["e2e4", "e7e5", "g1f3", "d7d6"]
            black = ["d2d4", "d7d5", "b1c3", "g8f6"]
            lichess_bot.save_losing_prefix(path, "white", white)
            lichess_bot.save_losing_prefix(path, "black", black)
            moves, source, translated = lichess_bot.load_prefix_for_color(path, "black")
            self.assertEqual(moves, black)
            self.assertEqual(source, "black")
            self.assertFalse(translated)

    def test_missing_color_prefix_does_not_borrow_other_color(self):
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "prefixes.json")
            white = ["e2e4", "e7e5", "g1f3", "b8c6"]
            lichess_bot.save_losing_prefix(path, "white", white)
            moves, source, translated = lichess_bot.load_prefix_for_color(path, "black")
            self.assertEqual(moves, [])
            self.assertEqual(source, "black")
            self.assertFalse(translated)

    def test_capture_recapture_line_is_loaded_verbatim(self):
        line = [
            "e2e4", "e7e5", "g1f3", "d7d6", "f1c4", "f7f6",
            "c2c3", "g8h6", "d2d4", "h6g4", "h2h3", "g4h6",
            "c1h6", "g7h6", "f3h4", "a7a5", "b1d2", "e5d4",
            "d1h5", "e8d7", "c3d4", "a5a4", "g2g3", "d7c6", "h5b5",
        ]
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "prefixes.json")
            lichess_bot.save_losing_prefix(path, "black", line)
            moves, source, translated = lichess_bot.load_prefix_for_color(path, "black")
            self.assertEqual(moves, line)
            self.assertEqual(source, "black")
            self.assertFalse(translated)

    def test_only_a_loss_qualifies_for_prefix_replacement(self):
        self.assertTrue(
            lichess_bot.game_was_lost(
                {"status": "mate", "winner": "white"},
                "black",
            )
        )
        self.assertFalse(
            lichess_bot.game_was_lost(
                {"status": "mate", "winner": "white"},
                "white",
            )
        )
        self.assertFalse(
            lichess_bot.game_was_lost(
                {"status": "draw", "winner": None},
                "black",
            )
        )
        self.assertFalse(
            lichess_bot.game_was_lost(
                {"status": "aborted", "winner": "white"},
                "black",
            )
        )

    def test_game_color_does_not_require_an_opponent_id(self):
        color = lichess_bot.game_color(
            {
                "white": {"userId": "mybot"},
                "black": {"name": "Anonymous player"},
            },
            "mybot",
        )
        self.assertEqual(color, "white")

    def test_game_color_identifies_bot_from_name(self):
        color = lichess_bot.game_color(
            {
                "white": {"id": "opponent"},
                "black": {"name": "MyBot"},
            },
            "mybot",
        )
        self.assertEqual(color, "black")

    def test_game_color_errors_if_bot_is_not_in_game(self):
        with self.assertRaisesRegex(RuntimeError, "does not identify this bot"):
            lichess_bot.game_color(
                {"white": {"id": "someone"}, "black": {"id": "another"}},
                "mybot",
            )

    def test_store_keeps_separate_prefixes_for_each_color(self):
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "prefixes.json")
            white = ["e2e4", "e7e5", "g1f3"]
            black = ["d2d4", "d7d5"]
            lichess_bot.save_losing_prefix(path, "white", white)
            lichess_bot.save_losing_prefix(path, "black", black)

            self.assertEqual(lichess_bot.load_opponent_prefix(path, "white"), white)
            self.assertEqual(lichess_bot.load_opponent_prefix(path, "black"), black)

    def test_new_game_reads_updated_prefix_store(self):
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "prefixes.json")
            first = ["e2e4", "e7e5"]
            second = ["d2d4", "d7d5"]
            lichess_bot.save_losing_prefix(path, "white", first)

            loaded = []

            class FakeEngine:
                def __init__(self, _path, _recording_dir, game_id, prefix, _engine_args=None):
                    loaded.append((game_id, list(prefix)))

            with mock.patch.object(lichess_bot, "UciEngine", FakeEngine):
                lichess_bot.start_game_engine("./chessy", [], None, path, "game-1", "white")
                lichess_bot.save_losing_prefix(path, "white", second)
                lichess_bot.start_game_engine("./chessy", [], None, path, "game-2", "white")

            self.assertEqual(loaded, [("game-1", first), ("game-2", second)])

    def test_loss_replaces_saved_line_even_when_shorter(self):
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "prefixes.json")
            original = ["e2e4", "e7e5", "g1f3"]
            replacement = ["d2d4"]
            self.assertTrue(lichess_bot.save_losing_prefix(path, "white", original))
            self.assertTrue(lichess_bot.save_losing_prefix(path, "white", replacement))
            self.assertEqual(lichess_bot.load_opponent_prefix(path, "white"), replacement)


class BotArgumentTests(unittest.TestCase):
    def test_forwards_repeated_engine_flags_and_values_verbatim(self):
        engine, engine_args, recording, prefix = lichess_bot.parse_bot_args([
            "./chessy", "-recording", "./games", "-prefix-store=./prefixes.json",
            "--atom-on", "IC", "--atom-off=CASTLE", "--custom-option", "17",
        ])
        self.assertEqual(engine, "./chessy")
        self.assertEqual(engine_args, [
            "--atom-on", "IC", "--atom-off=CASTLE", "--custom-option", "17",
        ])
        self.assertEqual(recording, os.path.abspath("./games"))
        self.assertEqual(prefix, os.path.abspath("./prefixes.json"))

    def test_engine_flags_can_be_used_without_explicit_engine_path(self):
        engine, engine_args, recording, _prefix = lichess_bot.parse_bot_args([
            "--atom-off", "IC", "--custom-option", "17", "-recording=./games",
        ])
        self.assertEqual(engine, "./chessy")
        self.assertEqual(engine_args, ["--atom-off", "IC", "--custom-option", "17"])
        self.assertEqual(recording, os.path.abspath("./games"))

    def test_double_dash_forwards_remaining_arguments(self):
        engine, engine_args, _recording, _prefix = lichess_bot.parse_bot_args([
            "./chessy", "--", "-odd-flag", "value",
        ])
        self.assertEqual(engine, "./chessy")
        self.assertEqual(engine_args, ["-odd-flag", "value"])

    def test_wrapper_options_require_values(self):
        with self.assertRaisesRegex(ValueError, "-recording requires"):
            lichess_bot.parse_bot_args(["-recording"])
        with self.assertRaisesRegex(ValueError, "-prefix-store requires"):
            lichess_bot.parse_bot_args(["-prefix-store"])

    def test_best_move_captures_chessy_info_string_report(self):
        class FakeProcess:
            def __init__(self):
                self.stdout = iter([
                    "info depth 8 score cp 23\n",
                    "info string Chessy atoms=IC,attack gain=100 loss=200 net=-100 fatal_loss=300\n",
                    "bestmove e2e4\n",
                ])

        engine = lichess_bot.UciEngine.__new__(lichess_bot.UciEngine)
        engine.process = FakeProcess()
        sent = []
        engine.send = sent.append
        self.assertEqual(engine.best_move(""), "e2e4")
        self.assertEqual(sent, ["position startpos", "go"])
        self.assertEqual(engine.last_report, {
            "atoms": ["IC", "attack"], "gain": 100, "loss": 200,
            "net": -100, "fatal_loss": 300,
        })

    def test_best_move_clears_report_when_engine_emits_none(self):
        class FakeProcess:
            stdout = iter(["bestmove d2d4\n"])

        engine = lichess_bot.UciEngine.__new__(lichess_bot.UciEngine)
        engine.process = FakeProcess()
        engine.last_report = {"atoms": ["STALE"]}
        engine.send = lambda _command: None
        self.assertEqual(engine.best_move(""), "d2d4")
        self.assertIsNone(engine.last_report)

    def test_engine_receives_flags_before_bridge_recording_argument(self):
        class FakeStdin:
            def write(self, _value):
                pass
            def flush(self):
                pass

        class FakeProcess:
            def __init__(self):
                self.stdin = FakeStdin()
                self.stdout = iter(["uciok\n", "readyok\n"])
            def poll(self):
                return None
            def wait(self, timeout=None):
                return 0

        with mock.patch.object(lichess_bot.subprocess, "Popen", return_value=FakeProcess()) as popen:
            with mock.patch.object(lichess_bot.os, "makedirs"):
                engine = lichess_bot.UciEngine(
                    "./chessy", "./tmp-games", "game", [],
                    ["--atom-on", "IC", "--atom-off=CASTLE"],
                )
                engine.close()
        argv = popen.call_args.args[0]
        self.assertEqual(argv[1:4], ["--atom-on", "IC", "--atom-off=CASTLE"])
        self.assertEqual(argv[4], "-recording")
        self.assertEqual(argv[5], os.path.abspath("./tmp-games"))


if __name__ == "__main__":
    unittest.main()
