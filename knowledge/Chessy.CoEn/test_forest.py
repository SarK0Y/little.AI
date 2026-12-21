import json
import os
import subprocess
import tempfile
import unittest
from pathlib import Path

import forest


class ForestTests(unittest.TestCase):
    def test_parse_recorded_results_and_branch_metadata(self):
        self.assertEqual(forest.parse_game_line("1-0 @12 @chessy=black e2e4 e7e5"),
                         ("white", ["e2e4", "e7e5"], "black"))
        self.assertEqual(forest.parse_game_line("0-1 e2e4 e7e5"),
                         ("black", ["e2e4", "e7e5"], None))
        self.assertEqual(forest.parse_game_line("1/2 e2e4 e7e5"),
                         ("draw", ["e2e4", "e7e5"], None))
        self.assertIsNone(forest.parse_game_line("* e2e4"))

    def test_premise_diagnostics(self):
        rows = [{"ply": 3, "move": "g1f3", "side": "white", "gain": 100,
                 "loss": 200, "net": -100, "al_cost": 0, "ic_delta": -1,
                 "support": 0, "ms_delta": -2, "ms_broken": 3, "ms_fresh": 1,
                 "atoms": ["LOOSE", "HANG"]}]
        got = forest.premises(rows)
        self.assertEqual(got[0]["premises"],
                         ["BAD_TEMPO", "BAD_EXCHANGE", "BAD_SUPPORT"])

    def test_c_engine_diagnostic_json(self):
        engine = Path(__file__).with_name("chessy")
        if not engine.exists():
            self.skipTest("build chessy first")
        rows = forest.diagnose(engine, ["e2e4", "e7e5", "g1f3"])
        self.assertEqual([r["move"] for r in rows], ["e2e4", "e7e5", "g1f3"])
        self.assertEqual(rows[0]["side"], "white")
        self.assertIn("ms_delta", rows[0])
        self.assertIn("pe_worst", rows[0])
        self.assertIn("pe_repeat_delta", rows[0])
        self.assertGreater(rows[0]["pe_nodes"], 0)
        # Opening pawn moves can break links without constituting a support failure.
        self.assertNotIn("BAD_SUPPORT", forest.premises(rows[:2])[0]["premises"] if forest.premises(rows[:2]) else [])

    def test_live_engine_uses_stable_forest_and_falls_back(self):
        engine = Path(__file__).with_name("chessy")
        if not engine.exists():
            self.skipTest("build chessy first")
        with tempfile.TemporaryDirectory() as tmp:
            index = Path(tmp) / "stable.tsv"
            index.write_text("# test forest; paradigm=tempo_pe_v1\nwhite 2 1 e2e4 e7e5 g1f3\n", encoding="utf-8")
            base_env = os.environ.copy()
            base_env.update({"CHESSY_MEM": "none", "CHESSY_BOOK": "none", "CHESSY_BOOK_OFF": "1"})
            forest_env = dict(base_env, CHESSY_FOREST=str(index))
            fallback_env = dict(base_env, CHESSY_FOREST="none")
            chosen = subprocess.run([str(engine), "bestmove"], env=forest_env,
                                    check=True, capture_output=True, text=True).stdout.strip()
            fallback = subprocess.run([str(engine), "bestmove"], env=fallback_env,
                                      check=True, capture_output=True, text=True).stdout.strip()
            self.assertEqual(chosen, "e2e4")
            self.assertEqual(fallback, "d2d4")
            trace = subprocess.run([str(engine), "why"], env=forest_env,
                                   check=True, capture_output=True, text=True).stdout
            self.assertIn("stable-won prefix", trace)

    def test_legacy_forest_without_tempo_paradigm_is_ignored(self):
        engine = Path(__file__).with_name("chessy")
        if not engine.exists():
            self.skipTest("build chessy first")
        with tempfile.TemporaryDirectory() as tmp:
            index = Path(tmp) / "legacy.tsv"
            index.write_text("# old forest\nwhite 999 1 e2e4 e7e5 g1f3\n", encoding="utf-8")
            env = os.environ.copy()
            env.update({"CHESSY_MEM": "none", "CHESSY_BOOK": "none",
                        "CHESSY_BOOK_OFF": "1", "CHESSY_FOREST": str(index)})
            chosen = subprocess.run([str(engine), "bestmove"], env=env,
                                    check=True, capture_output=True, text=True).stdout.strip()
            self.assertEqual(chosen, "d2d4")

    def test_prefix_priority_is_stable_win_draw_then_perhaps_win_draw(self):
        engine = Path(__file__).with_name("chessy")
        if not engine.exists():
            self.skipTest("build chessy first")
        with tempfile.TemporaryDirectory() as tmp:
            index = Path(tmp) / "priority.tsv"
            env = os.environ.copy()
            env.update({"CHESSY_MEM": "none", "CHESSY_BOOK": "none",
                        "CHESSY_BOOK_OFF": "1", "CHESSY_FOREST": str(index)})
            rows = [
                "stable_won white 1 c2c4 e7e5",
                "stable_draw white 999 d2d4 d7d5",
                "perhaps_won white 999 b1c3 g8f6",
                "perhaps_draw white 999 a2a4 a7a5",
            ]
            cases = [
                (rows, "c2c4"),
                (rows[1:], "d2d4"),
                (rows[2:], "b1c3"),
                (rows[3:], "a2a4"),
            ]
            for selected, expected in cases:
                index.write_text("# test forest; paradigm=tempo_pe_v1\n" + "\n".join(selected) + "\n", encoding="utf-8")
                chosen = subprocess.run([str(engine), "bestmove"], env=env,
                                        check=True, capture_output=True, text=True).stdout.strip()
                self.assertEqual(chosen, expected)

    def test_engine_records_chessy_color_metadata(self):
        engine = Path(__file__).with_name("chessy")
        if not engine.exists():
            self.skipTest("build chessy first")
        with tempfile.TemporaryDirectory() as tmp:
            env = os.environ.copy()
            env.update({"CHESSY_RECORDING_DIR": tmp, "CHESSY_GAME_ID": "forest-meta-test",
                        "CHESSY_GAME_COLOR": "black", "CHESSY_MEM": "none",
                        "CHESSY_BOOK": "none", "CHESSY_BOOK_OFF": "1"})
            subprocess.run([str(engine), "selfplay", "1"], env=env, check=True,
                           stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
            record = Path(tmp) / "forest-meta-test.game"
            self.assertTrue(record.exists())
            parsed = forest.parse_game_line(record.read_text(encoding="utf-8").strip())
            self.assertIsNotNone(parsed)
            self.assertEqual(parsed[2], "black")

    def test_perhaps_keeps_wins_and_draws_as_separate_tiers(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            games = root / "games"
            games.mkdir()
            (games / "draw.game").write_text(
                "1/2 @chessy=white e2e4 e7e5\n", encoding="utf-8")
            (games / "win.game").write_text(
                "1-0 @chessy=white e2e4 e7e5\n", encoding="utf-8")
            original = forest.diagnose_many
            forest.diagnose_many = lambda _engine, move_lists, *settings: [[
                {"ply": i + 1, "move": m, "side": "white" if i % 2 == 0 else "black",
                 "gain": 0, "loss": 0, "net": 10, "al_cost": 0,
                 "ic_delta": 2, "support": 0, "ms_delta": 1,
                 "ms_broken": 0, "ms_fresh": 0} for i, m in enumerate(moves)]
                for moves in move_lists]
            try:
                args = type("Args", (), {"forest": str(root / "forest"),
                    "engine": str(root / "chessy"), "inputs": [str(games)],
                    "length": 2, "min_losses": 2, "min_positive": 1, "reset": False})()
                self.assertEqual(forest.learn(args), 0)
            finally:
                forest.diagnose_many = original
            data = json.loads((root / "forest/perhaps/prefixes.json").read_text())
            self.assertEqual(len(data["prefixes"]), 2)
            by_result = {item["result"]: item for item in data["prefixes"]}
            self.assertEqual(set(by_result), {"win", "draw"})
            for item in by_result.values():
                self.assertEqual(item["side"], "white")
                self.assertEqual(item["moves"], ["e2e4", "e7e5"])
                self.assertEqual(item["observations"], 1)
            runtime = (root / "forest/prefixes/stable.tsv").read_text(encoding="utf-8")
            self.assertIn("perhaps_won white 1 e2e4 e7e5", runtime)
            self.assertIn("perhaps_draw white 1 e2e4 e7e5", runtime)

    def test_learn_stable_and_candidate_prefixes(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            games = root / "games"
            games.mkdir()
            # Two loss records share the same 2-ply prefix; another game
            # validates that exact prefix with a positive result.
            (games / "a.game").write_text("0-1 e2e4 e7e5 g1f3\n", encoding="utf-8")
            (games / "b.game").write_text("0-1 e2e4 e7e5 b1c3\n", encoding="utf-8")
            (games / "c.game").write_text("1-0 e2e4 e7e5 g1f3\n", encoding="utf-8")
            # Replace diagnostics with a deterministic cheap test double.
            original = forest.diagnose_many
            forest.diagnose_many = lambda _engine, move_lists, *settings: [[
                {"ply": i + 1, "move": m, "side": "white" if i % 2 == 0 else "black",
                 "gain": 0, "loss": 0, "net": 0, "al_cost": 0,
                 "ic_delta": 0, "support": 0, "ms_delta": 0,
                 "ms_broken": 0, "ms_fresh": 0} for i, m in enumerate(moves)]
                for moves in move_lists]
            try:
                args = type("Args", (), {"forest": str(root / "forest"),
                    "engine": str(root / "chessy"), "inputs": [str(games)],
                    "length": 2, "min_losses": 2, "min_positive": 1, "reset": False})()
                self.assertEqual(forest.learn(args), 0)
                # A later learn call with only a new recording retains the old
                # observations and adds the new game instead of rebuilding empty.
                (games / "d.game").write_text("0-1 d2d4 d7d5 c2c4\n", encoding="utf-8")
                self.assertEqual(forest.learn(args), 0)
            finally:
                forest.diagnose_many = original
            data = json.loads((root / "forest/prefixes/stable.json").read_text())
            self.assertEqual(len(data["prefixes"]), 1)
            self.assertEqual(data["prefixes"][0]["moves"], ["e2e4", "e7e5"])
            self.assertEqual(data["prefixes"][0]["side"], "white")
            runtime_index = (root / "forest/prefixes/stable.tsv").read_text(encoding="utf-8")
            self.assertIn("stable_won white 20 e2e4 e7e5", runtime_index)
            cached = json.loads((root / "forest/observations.json").read_text())
            self.assertEqual(len(cached["games"]), 4)


if __name__ == "__main__":
    unittest.main()
