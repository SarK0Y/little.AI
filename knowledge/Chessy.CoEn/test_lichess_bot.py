import os
import tempfile
import unittest
from unittest import mock

import lichess_bot

WORKSPACE = os.path.dirname(os.path.abspath(__file__))


class OpponentPrefixTests(unittest.TestCase):
    def test_each_color_uses_its_own_prefix(self):
        self.assertEqual(lichess_bot.selected_prefix_color("black"), "black")
        self.assertEqual(lichess_bot.selected_prefix_color("white"), "white")

    def test_black_uses_its_own_prefix_without_translation(self):
        with tempfile.TemporaryDirectory(dir=WORKSPACE) as directory:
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
        with tempfile.TemporaryDirectory(dir=WORKSPACE) as directory:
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
        with tempfile.TemporaryDirectory(dir=WORKSPACE) as directory:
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

    def test_completed_result_maps_wins_losses_draws_and_ignores_aborts(self):
        self.assertEqual(lichess_bot.completed_result({"status": "mate", "winner": "white"}), "1-0")
        self.assertEqual(lichess_bot.completed_result({"status": "resign", "winner": "black"}), "0-1")
        self.assertEqual(lichess_bot.completed_result({"status": "draw", "winner": None}), "1/2")
        self.assertIsNone(lichess_bot.completed_result({"status": "aborted"}))
        self.assertIsNone(lichess_bot.completed_result({"status": "started"}))

    def test_completed_record_overwrites_provisional_engine_record(self):
        with tempfile.TemporaryDirectory(dir=WORKSPACE) as directory:
            path = os.path.join(directory, "game-1.game")
            with open(path, "w", encoding="utf-8") as stream:
                stream.write("* @chessy=black e2e4 e7e5\n")
            result = lichess_bot.write_completed_record(
                directory, "game-1", {"status": "resign", "winner": "white",
                                      "moves": "e2e4 e7e5"}, "black")
            self.assertEqual(result, path)
            with open(path, encoding="utf-8") as stream:
                self.assertEqual(stream.read(), "1-0 @chessy=black e2e4 e7e5\n")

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
        with tempfile.TemporaryDirectory(dir=WORKSPACE) as directory:
            path = os.path.join(directory, "prefixes.json")
            white = ["e2e4", "e7e5", "g1f3"]
            black = ["d2d4", "d7d5"]
            lichess_bot.save_losing_prefix(path, "white", white)
            lichess_bot.save_losing_prefix(path, "black", black)

            self.assertEqual(lichess_bot.load_opponent_prefix(path, "white"), white)
            self.assertEqual(lichess_bot.load_opponent_prefix(path, "black"), black)

    def test_new_game_ignores_the_prefix_store_while_replay_is_disabled(self):
        with tempfile.TemporaryDirectory(dir=WORKSPACE) as directory:
            path = os.path.join(directory, "prefixes.json")
            first = ["e2e4", "e7e5"]
            second = ["d2d4", "d7d5"]
            lichess_bot.save_losing_prefix(path, "white", first)

            loaded = []

            class FakeEngine:
                def __init__(self, _path, _recording_dir, game_id, prefix, _engine_args=None, chessy_color=None):
                    loaded.append((game_id, list(prefix) if prefix else [], chessy_color))

            with mock.patch.object(lichess_bot, "UciEngine", FakeEngine):
                lichess_bot.start_game_engine("./chessy", [], None, path, "game-1", "white")
                lichess_bot.save_losing_prefix(path, "white", second)
                lichess_bot.start_game_engine("./chessy", [], None, path, "game-2", "white")

            self.assertEqual(loaded, [("game-1", [], "white"), ("game-2", [], "white")])

    def test_first_capture_ply_is_one_based(self):
        self.assertEqual(
            lichess_bot.first_capture_ply(["e2e4", "e7e5", "g1f3", "b8c6", "f3e5"]),
            5,
        )
        self.assertIsNone(lichess_bot.first_capture_ply(["e2e4", "e7e5", "g1f3"]))

    def test_first_loss_seeds_floor_half_of_first_capture_ply(self):
        with tempfile.TemporaryDirectory(dir=WORKSPACE) as directory:
            path = os.path.join(directory, "prefixes.json")
            moves = ["e2e4", "e7e5", "g1f3", "b8c6", "f3e5", "d7d6"]
            growth = lichess_bot.grow_losing_prefix(path, "white", moves)
            self.assertEqual(growth["first_kill"], 5)
            self.assertEqual(growth["prefix_len"], 2)
            self.assertEqual(lichess_bot.load_opponent_prefix(path, "white"), moves[:2])

    def test_each_later_loss_grows_previous_prefix_by_exactly_one(self):
        with tempfile.TemporaryDirectory(dir=WORKSPACE) as directory:
            path = os.path.join(directory, "prefixes.json")
            first = ["e2e4", "e7e5", "g1f3", "b8c6", "f3e5"]
            second = ["d2d4", "d7d5", "c2c4", "e7e6", "b1c3", "g8f6"]
            third = ["c2c4", "e7e5", "b1c3", "g8f6", "g1f3", "d7d5", "f3e5"]
            self.assertEqual(lichess_bot.grow_losing_prefix(path, "white", first)["prefix_len"], 2)
            self.assertEqual(lichess_bot.grow_losing_prefix(path, "white", second)["prefix_len"], 3)
            self.assertEqual(lichess_bot.load_opponent_prefix(path, "white"), second[:3])
            self.assertEqual(lichess_bot.grow_losing_prefix(path, "white", third)["prefix_len"], 4)
            self.assertEqual(lichess_bot.load_opponent_prefix(path, "white"), third[:4])


    def test_start_prefix_from_caps_only_the_initial_prefix(self):
        with tempfile.TemporaryDirectory(dir=WORKSPACE) as directory:
            path = os.path.join(directory, "prefixes.json")
            first = ["e2e4", "e7e5", "g1f3", "b8c6", "f3e5", "d7d6"]
            second = ["d2d4", "d7d5", "c2c4", "e7e6", "b1c3", "g8f6"]
            growth = lichess_bot.grow_losing_prefix(path, "white", first, 1)
            self.assertEqual(growth["prefix_len"], 1)
            self.assertEqual(lichess_bot.load_opponent_prefix(path, "white"), first[:1])
            growth = lichess_bot.grow_losing_prefix(path, "white", second, 1)
            self.assertEqual(growth["prefix_len"], 2)
            self.assertEqual(lichess_bot.load_opponent_prefix(path, "white"), second[:2])

    def test_start_prefix_from_does_not_extend_a_shorter_capture_seed(self):
        with tempfile.TemporaryDirectory(dir=WORKSPACE) as directory:
            path = os.path.join(directory, "prefixes.json")
            moves = ["e2e4", "e7e5", "g1f3", "b8c6", "f3e5", "d7d6"]
            growth = lichess_bot.grow_losing_prefix(path, "white", moves, 20)
            self.assertEqual(growth["prefix_len"], 2)

    def test_first_loss_without_capture_does_not_create_a_prefix(self):
        with tempfile.TemporaryDirectory(dir=WORKSPACE) as directory:
            path = os.path.join(directory, "prefixes.json")
            self.assertIsNone(lichess_bot.grow_losing_prefix(
                path, "white", ["e2e4", "e7e5", "g1f3"]
            ))
            self.assertEqual(lichess_bot.load_opponent_prefix(path, "white"), [])


class BotArgumentTests(unittest.TestCase):
    def test_forwards_repeated_engine_flags_and_values_verbatim(self):
        engine, engine_args, recording, prefix, start_from = lichess_bot.parse_bot_args([
            "./chessy", "-recording", "./games", "-prefix-store=./prefixes.json",
            "--atom-on", "IC", "--atom-off=CASTLE", "--custom-option", "17",
            "-start-prefix-from", "3",
        ])
        self.assertEqual(engine, "./chessy")
        self.assertEqual(engine_args, [
            "--atom-on", "IC", "--atom-off=CASTLE", "--custom-option", "17",
        ])
        self.assertEqual(recording, os.path.abspath("./games"))
        self.assertEqual(prefix, os.path.abspath("./prefixes.json"))
        self.assertEqual(start_from, 3)

    def test_engine_flags_can_be_used_without_explicit_engine_path(self):
        engine, engine_args, recording, _prefix, _start_from = lichess_bot.parse_bot_args([
            "--atom-off", "IC", "--custom-option", "17", "-recording=./games",
        ])
        self.assertEqual(engine, "./chessy")
        self.assertEqual(engine_args, ["--atom-off", "IC", "--custom-option", "17"])
        self.assertEqual(recording, os.path.abspath("./games"))

    def test_double_dash_forwards_remaining_arguments(self):
        engine, engine_args, _recording, _prefix, _start_from = lichess_bot.parse_bot_args([
            "./chessy", "--", "-odd-flag", "value",
        ])
        self.assertEqual(engine, "./chessy")
        self.assertEqual(engine_args, ["-odd-flag", "value"])

    def test_wrapper_options_require_values(self):
        with self.assertRaisesRegex(ValueError, "-recording requires"):
            lichess_bot.parse_bot_args(["-recording"])
        with self.assertRaisesRegex(ValueError, "-prefix-store requires"):
            lichess_bot.parse_bot_args(["-prefix-store"])


    def test_start_prefix_from_accepts_equals_form(self):
        _engine, _args, _recording, _prefix, start_from = lichess_bot.parse_bot_args([
            "-start-prefix-from=7"
        ])
        self.assertEqual(start_from, 7)

    def test_wall_kick_is_forwarded_to_the_engine(self):
        for args in (["--wall-kick", "50"], ["--wall-kick=50"]):
            with self.subTest(args=args):
                with mock.patch.object(lichess_bot, "engine_supports_wall_kick", return_value=True):
                    _engine, engine_args, _recording, _prefix, _start_from = lichess_bot.parse_bot_args(
                        ["./chessy"] + args)
                self.assertEqual(engine_args, ["--wall-kick", "50"])

    def test_wall_kick_keeps_other_engine_flags(self):
        with mock.patch.object(lichess_bot, "engine_supports_wall_kick", return_value=True):
            _engine, engine_args, _recording, _prefix, _start_from = lichess_bot.parse_bot_args([
                "./chessy", "--atom-on", "IC", "--wall-kick", "7",
            ])
        self.assertEqual(engine_args, ["--atom-on", "IC", "--wall-kick", "7"])

    def test_wall_kick_is_dropped_for_an_engine_that_rejects_it(self):
        with mock.patch.object(lichess_bot, "engine_supports_wall_kick", return_value=False):
            _engine, engine_args, _recording, _prefix, _start_from = lichess_bot.parse_bot_args([
                "./chessy", "--atom-on", "IC", "--wall-kick", "7",
            ])
        self.assertEqual(engine_args, ["--atom-on", "IC"])

    def test_wall_kick_is_not_sent_when_absent(self):
        _engine, engine_args, _recording, _prefix, _start_from = lichess_bot.parse_bot_args([
            "./chessy", "--atom-on", "IC",
        ])
        self.assertEqual(engine_args, ["--atom-on", "IC"])

    def test_wall_kick_reaches_the_engine_process(self):
        started = {}

        class FakeProcess:
            def __init__(self, args, **kwargs):
                started["args"] = args
                self.stdin = mock.MagicMock()
                self.stdout = iter(["uciok\n", "readyok\n"])
                self.poll = lambda: None

            def __enter__(self):
                return self

            def __exit__(self, *_exc):
                return False

        with mock.patch.object(lichess_bot.subprocess, "Popen", FakeProcess):
            lichess_bot.UciEngine("./chessy", engine_args=["--wall-kick", "50"])
        self.assertIn("--wall-kick", started["args"])
        index = started["args"].index("--wall-kick")
        self.assertEqual(started["args"][index + 1], "50")

    def test_wall_kick_requires_non_negative_integer(self):
        for args in (["--wall-kick"], ["--wall-kick", "-3"], ["--wall-kick", "abc"]):
            with self.subTest(args=args):
                with self.assertRaisesRegex(ValueError, "--wall-kick requires"):
                    lichess_bot.parse_bot_args(args)

    def test_start_prefix_from_requires_positive_integer(self):
        for args in (["-start-prefix-from"], ["-start-prefix-from", "0"],
                     ["-start-prefix-from", "abc"]):
            with self.subTest(args=args):
                with self.assertRaisesRegex(ValueError, "-start-prefix-from requires"):
                    lichess_bot.parse_bot_args(args)

    def test_best_move_captures_chessy_report_with_masked_observations(self):
        class FakeProcess:
            def __init__(self):
                self.stdout = iter([
                    "info depth 8 score cp 23\n",
                    "info string Chessy atoms=IC,attack masked=good_potential gain=100 loss=200 net=-100 fatal_loss=300\n",
                    "bestmove e2e4\n",
                ])

        engine = lichess_bot.UciEngine.__new__(lichess_bot.UciEngine)
        engine.process = FakeProcess()
        sent = []
        engine.send = sent.append
        self.assertEqual(engine.best_move(""), "e2e4")
        self.assertEqual(sent, ["position startpos", "go"])
        self.assertEqual(engine.last_report, {
            "atoms": ["IC", "attack"], "masked": ["good_potential"],
            "gain": 100, "loss": 200, "net": -100, "fatal_loss": 300,
        })

    def test_best_move_remains_compatible_with_legacy_chessy_report(self):
        class FakeProcess:
            stdout = iter([
                "info string Chessy atoms=IC,attack gain=100 loss=200 net=-100\n",
                "bestmove e2e4\n",
            ])

        engine = lichess_bot.UciEngine.__new__(lichess_bot.UciEngine)
        engine.process = FakeProcess()
        engine.send = lambda _command: None
        self.assertEqual(engine.best_move(""), "e2e4")
        self.assertEqual(engine.last_report, {
            "atoms": ["IC", "attack"], "masked": [],
            "gain": 100, "loss": 200, "net": -100, "fatal_loss": None,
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
        env = popen.call_args.kwargs["env"]
        self.assertNotIn("CHESSY_FOREST", env)
        self.assertTrue(env["CHESSY_PERHAPS"].endswith(os.path.join("forest", "perhaps")))
        self.assertEqual(argv[1:4], ["--atom-on", "IC", "--atom-off=CASTLE"])
        self.assertEqual(argv[4], "-recording")
        self.assertEqual(argv[5], os.path.abspath("./tmp-games"))


if __name__ == "__main__":
    unittest.main()
