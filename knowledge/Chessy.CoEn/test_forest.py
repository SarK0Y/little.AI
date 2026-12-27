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

    def test_perhaps_records_opponent_wins_and_both_draw_sides(self):
        # Perhaps holds the games Chessy did not win: a loss is the opponent's
        # winning line, a draw is kept for both sides, a Chessy win is skipped
        # (a game we can already win has nothing to teach).
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            games = root / "games"
            games.mkdir()
            (games / "draw.game").write_text(
                "1/2 @chessy=white e2e4 e7e5\n", encoding="utf-8")
            (games / "loss.game").write_text(
                "0-1 @chessy=white e2e4 e7e5\n", encoding="utf-8")
            (games / "win.game").write_text(
                "1-0 @chessy=white d2d4 d7d5\n", encoding="utf-8")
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
            self.assertEqual(len(data["prefixes"]), 3)
            by_key = {(item["side"], item["result"]): item for item in data["prefixes"]}
            self.assertEqual(set(by_key), {("black", "win"), ("white", "draw"), ("black", "draw")})
            for item in by_key.values():
                self.assertEqual(item["moves"], ["e2e4", "e7e5"])
                self.assertEqual(item["observations"], 1)
            runtime = (root / "forest/prefixes/stable.tsv").read_text(encoding="utf-8")
            self.assertIn("perhaps_won black 1 e2e4 e7e5", runtime)
            self.assertIn("perhaps_draw white 1 e2e4 e7e5", runtime)
            self.assertIn("perhaps_draw black 1 e2e4 e7e5", runtime)
            self.assertNotIn("perhaps_won white", runtime)

    def test_perhaps_prefix_length_equals_whole_game_length(self):
        # A new perhaps prefix keeps the length of the game it is recorded
        # from: the whole line, never the --length slice. The record is a
        # Chessy loss, so the line is stored for the opponent that won it.
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            games = root / "games"
            games.mkdir()
            (games / "loss.game").write_text(
                "0-1 @chessy=white e2e4 e7e5 g1f3 b8c6 f1c4\n", encoding="utf-8")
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
            self.assertEqual(len(data["prefixes"]), 1)
            item = data["prefixes"][0]
            self.assertEqual(item["moves"], ["e2e4", "e7e5", "g1f3", "b8c6", "f1c4"])
            self.assertEqual(item["length"], 5)
            self.assertEqual(item["side"], "black")
            self.assertEqual(item["result"], "win")
            runtime = (root / "forest/prefixes/stable.tsv").read_text(encoding="utf-8")
            self.assertIn("perhaps_won black 1 e2e4 e7e5 g1f3 b8c6 f1c4", runtime)

    def test_add_appends_recorded_game_as_is_without_learning(self):
        # The post-game step is only "add the game": nothing is replayed,
        # diagnosed or ranked, and re-adding the same line just counts it again.
        # The record is a Chessy loss, so it is kept as the opponent's win.
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            record = root / "game.game"
            record.write_text("0-1 @chessy=white e2e4 e7e5 g1f3\n", encoding="utf-8")
            args = type("Args", (), {"forest": str(root / "forest"), "game": str(record)})()
            original = forest.diagnose_many
            forest.diagnose_many = lambda *a, **k: (_ for _ in ()).throw(
                AssertionError("add must not run a diagnosis"))
            try:
                self.assertEqual(forest.add(args), 0)
                self.assertEqual(forest.add(args), 0)
                # A Chessy win adds nothing: only losses and draws are recorded.
                won = root / "won.game"
                won.write_text("1-0 @chessy=white d2d4 d7d5\n", encoding="utf-8")
                self.assertEqual(forest.add(type("Args", (), {
                    "forest": str(root / "forest"), "game": str(won)})()), 0)
            finally:
                forest.diagnose_many = original
            data = json.loads((root / "forest/perhaps/prefixes.json").read_text())
            self.assertEqual(len(data["prefixes"]), 1)
            item = data["prefixes"][0]
            self.assertEqual(item["moves"], ["e2e4", "e7e5", "g1f3"])
            self.assertEqual(item["side"], "black")
            self.assertEqual(item["result"], "win")
            self.assertEqual(item["length"], 3)
            self.assertEqual(item["observations"], 2)
            self.assertNotIn("quality", item)
            # The CLI subcommand works too, and a fresh forest keeps the stable
            # rows it already had (none here) alongside the new perhaps row.
            cli_root = root / "cli-forest"
            proc = subprocess.run(
                [str(Path(forest.__file__)), "--forest", str(cli_root), "add", str(record)],
                text=True, capture_output=True)
            self.assertEqual(proc.returncode, 0, proc.stderr)
            runtime = (cli_root / "prefixes" / "stable.tsv").read_text(encoding="utf-8")
            self.assertIn("paradigm=tempo_pe_v1", runtime.splitlines()[0])
            self.assertIn("perhaps_won black 1 e2e4 e7e5 g1f3", runtime)

    @unittest.skipUnless(os.environ.get("PGN_EXTRACT") or forest.PGN_EXTRACT.is_file(),
                         "pgn-extract is not built")
    def test_add_imports_pgn_games_via_pgn_extract(self):
        # pgn-extract -Wuci turns a PGN into UCI moves plus the result; a game
        # whose White/Black tag is Chessy's name is kept as a .game record
        # would be (loss -> opponent's win, draw -> both sides, win -> nothing),
        # an untagged game is a legacy record, and an unfinished one is skipped.
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            pgn = root / "games.pgn"
            pgn.write_text('[Event "a"]\n[White "Chessy"]\n[Result "0-1"]\n\n'
                           "1. d4 d5 2. c4 e6 3. Nc3 Nf6 4. Bg5 Be7 0-1\n\n"
                           '[Event "b"]\n[White "Chessy"]\n[Result "1-0"]\n\n'
                           "1. e4 e5 2. Nf3 Nc6 3. Bb5 a6 1-0\n\n"
                           '[Event "c"]\n[Result "1/2-1/2"]\n\n'
                           "1. Nf3 Nf6 2. g3 g6 1/2-1/2\n\n"
                           '[Event "d"]\n[White "Chessy"]\n[Result "*"]\n\n'
                           "1. f3 e5 2. g4 *\n\n"
                           '[Event "e"]\n[SetUp "1"]\n'
                           '[FEN "7k/P7/8/8/8/8/8/7K w - - 0 1"]\n'
                           '[Result "1-0"]\n\n1. a8=Q 1-0\n', encoding="utf-8")
            self.assertEqual(forest.records_from_pgn([pgn]), [
                {"result": "black", "moves": ["d2d4", "d7d5", "c2c4", "e7e6", "b1c3", "g8f6",
                                              "c1g5", "f8e7"],
                 "chessy_color": "white", "source": f"{pgn}:1"},
                {"result": "white", "moves": ["e2e4", "e7e5", "g1f3", "b8c6", "f1b5", "a7a6"],
                 "chessy_color": "white", "source": f"{pgn}:2"},
                {"result": "draw", "moves": ["g1f3", "g8f6", "g2g3", "g7g6"],
                 "chessy_color": None, "source": f"{pgn}:3"}])
            args = type("Args", (), {"forest": str(root / "forest"), "games": [str(pgn)],
                                     "chessy_name": "chessy"})()
            self.assertEqual(forest.add(args), 0)
            data = json.loads((root / "forest/perhaps/prefixes.json").read_text())
            self.assertEqual([(item["side"], item["result"], item["moves"][:2], item["observations"])
                              for item in data["prefixes"]],
                             [("black", "win", ["d2d4", "d7d5"], 1),
                              ("black", "draw", ["g1f3", "g8f6"], 1),
                              ("white", "draw", ["g1f3", "g8f6"], 1)])
            # An illegal score is rejected by pgn-extract and adds nothing.
            broken = root / "broken.pgn"
            broken.write_text('[Event "x"]\n\n1. e4 e5 2. Ke3 Qh4+ 1-0\n', encoding="utf-8")
            args = type("Args", (), {"forest": str(root / "forest"), "games": [str(broken)],
                                     "chessy_name": "chessy"})()
            self.assertEqual(forest.add(args), 1)
            self.assertEqual(len(json.loads(
                (root / "forest/perhaps/prefixes.json").read_text())["prefixes"]), 3)

    @unittest.skipUnless(os.environ.get("PGN_EXTRACT") or forest.PGN_EXTRACT.is_file(),
                         "pgn-extract is not built")
    def test_pgn_promotion_moves_use_engine_uci_case(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "promo.pgn"
            path.write_text('[Result "1-0"]\n\n'
                            "1. a4 h5 2. a5 h4 3. a6 h3 4. axb7 hxg2 5. bxa8=Q gxh1=Q 1-0\n",
                            encoding="utf-8")
            got = forest.records_from_pgn([path])
            self.assertIn("b7a8q", got[0]["moves"])
            self.assertIn("g2h1q", got[0]["moves"])

    def test_engine_follows_whole_game_perhaps_prefix_deep_into_the_game(self):
        # The engine holds whole-game lines (longest recording: 149 plies),
        # so a perhaps prefix still guides far beyond any fixed prefix length.
        engine = Path(__file__).with_name("chessy")
        games_file = Path(__file__).with_name("chessy.games")
        if not engine.exists() or not games_file.exists():
            self.skipTest("build chessy and keep chessy.games beside it")
        parsed = forest.parse_game_line(games_file.read_text(encoding="utf-8").splitlines()[0])
        self.assertIsNotNone(parsed)
        moves = parsed[1]
        self.assertGreater(len(moves), 64)
        with tempfile.TemporaryDirectory() as tmp:
            perhaps = Path(tmp) / "prefixes.json"
            perhaps.write_text(json.dumps({"prefixes": [
                {"moves": moves, "result": "win", "side": "white", "observations": 1}]}),
                encoding="utf-8")
            env = os.environ.copy()
            env.update({"CHESSY_MEM": "none", "CHESSY_BOOK": "none", "CHESSY_FOREST": "none",
                        "CHESSY_PERHAPS": str(perhaps)})
            played, expected = " ".join(moves[:100]), moves[100]
            out = subprocess.run([str(engine), "--piece-economy"], env=env, check=True,
                                 input=f"position startpos moves {played}\ngo\n",
                                 capture_output=True, text=True).stdout
            self.assertIn(f"bestmove {expected}", out)
            self.assertIn("piece-economy=prefix(perhaps-won", out)

    def test_engine_drops_prefix_shorter_than_new_game_plus_2nd_moment(self):
        # The 2nd-moment length rule: a prefix guides only while its length
        # still reaches the length of the new game + 2 plies.  One ply before
        # the recorded line ends the prefix cannot supply the move and the
        # reply any more, so the original piece-economy behavior applies.
        engine = Path(__file__).with_name("chessy")
        games_file = Path(__file__).with_name("chessy.games")
        if not engine.exists() or not games_file.exists():
            self.skipTest("build chessy and keep chessy.games beside it")
        parsed = forest.parse_game_line(games_file.read_text(encoding="utf-8").splitlines()[0])
        self.assertIsNotNone(parsed)
        moves = parsed[1]
        self.assertGreater(len(moves), 64)
        with tempfile.TemporaryDirectory() as tmp:
            perhaps = Path(tmp) / "prefixes.json"
            perhaps.write_text(json.dumps({"prefixes": [
                {"moves": moves, "result": "win", "side": "white", "observations": 1}]}),
                encoding="utf-8")
            env = os.environ.copy()
            env.update({"CHESSY_MEM": "none", "CHESSY_BOOK": "none", "CHESSY_FOREST": "none",
                        "CHESSY_PERHAPS": str(perhaps)})
            # The game has played every recorded ply but the last one: the
            # line has a single ply left, which is shorter than the length of
            # the new game + the 2nd moment (2 plies), so the line is
            # exhausted and the original piece-economy behavior applies.
            played = " ".join(moves[:-1])
            out = subprocess.run([str(engine), "--piece-economy"], env=env, check=True,
                                 input=f"position startpos moves {played}\ngo\n",
                                 capture_output=True, text=True).stdout
            self.assertIn("bestmove", out)
            # The bare piece-economy behavior may legitimately repeat the
            # recorded move here; what must be absent is the prefix guidance.
            self.assertNotIn("piece-economy=prefix", out)

    def test_engine_fuses_a_line_1_to_3_moves_away(self):
        # Step 3 of the guidance: after the exact prefix (step 1) and the
        # sub-prefix (step 2) both miss, the engine takes the move of a line
        # whose stored position differs from the given position by 1-3 moves.
        # After d2d4 e7e5 the stored position after e2e4 e7e5 stands two board
        # moves away (pawns d2/e2/e4/d4), and no stored formation of the line
        # matches white's pawn on d4, so fusion is the step that must supply
        # the line's move g1f3.
        engine = Path(__file__).with_name("chessy")
        if not engine.exists():
            self.skipTest("build chessy first")
        with tempfile.TemporaryDirectory() as tmp:
            perhaps = Path(tmp) / "prefixes.json"
            perhaps.write_text(json.dumps({"prefixes": [
                {"moves": ["e2e4", "e7e5", "g1f3", "b8c6"],
                 "result": "win", "side": "white", "observations": 1}]}),
                encoding="utf-8")
            env = os.environ.copy()
            env.update({"CHESSY_MEM": "none", "CHESSY_BOOK": "none", "CHESSY_FOREST": "none",
                        "CHESSY_PERHAPS": str(perhaps)})
            out = subprocess.run([str(engine), "--piece-economy"], env=env, check=True,
                                 input="position startpos moves d2d4 e7e5\ngo\n",
                                 capture_output=True, text=True).stdout
            self.assertIn("bestmove g1f3", out)
            self.assertIn("piece-economy=fusion(perhaps-won", out)

    def test_no_fusion_flag_turns_the_step_off(self):
        engine = Path(__file__).with_name("chessy")
        if not engine.exists():
            self.skipTest("build chessy first")
        with tempfile.TemporaryDirectory() as tmp:
            perhaps = Path(tmp) / "prefixes.json"
            perhaps.write_text(json.dumps({"prefixes": [
                {"moves": ["e2e4", "e7e5", "g1f3", "b8c6"],
                 "result": "win", "side": "white", "observations": 1}]}),
                encoding="utf-8")
            env = os.environ.copy()
            env.update({"CHESSY_MEM": "none", "CHESSY_BOOK": "none", "CHESSY_FOREST": "none",
                        "CHESSY_PERHAPS": str(perhaps)})
            out = subprocess.run([str(engine), "--piece-economy", "--no-fusion"], env=env,
                                 check=True, input="position startpos moves d2d4 e7e5\ngo\n",
                                 capture_output=True, text=True).stdout
            self.assertIn("bestmove", out)
            self.assertNotIn("bestmove g1f3", out)
            self.assertNotIn("fusion", out)

    def test_fusion_stands_behind_the_sub_prefix(self):
        # The decision stack order: prefix, sub-prefix, fusion, fallback.  After
        # e2e4 e7e6 white's own pieces stand exactly as in the stored line at
        # its second own position, so the sub-prefix supplies g1f3 and fusion
        # is not consulted.
        engine = Path(__file__).with_name("chessy")
        if not engine.exists():
            self.skipTest("build chessy first")
        with tempfile.TemporaryDirectory() as tmp:
            perhaps = Path(tmp) / "prefixes.json"
            perhaps.write_text(json.dumps({"prefixes": [
                {"moves": ["e2e4", "e7e5", "g1f3", "b8c6"],
                 "result": "win", "side": "white", "observations": 1}]}),
                encoding="utf-8")
            env = os.environ.copy()
            env.update({"CHESSY_MEM": "none", "CHESSY_BOOK": "none", "CHESSY_FOREST": "none",
                        "CHESSY_PERHAPS": str(perhaps)})
            out = subprocess.run([str(engine), "--piece-economy"], env=env, check=True,
                                 input="position startpos moves e2e4 e7e6\ngo\n",
                                 capture_output=True, text=True).stdout
            self.assertIn("bestmove g1f3", out)
            self.assertIn("piece-economy=sub-prefix(perhaps-won", out)
            self.assertNotIn("piece-economy=fusion", out)

    def test_voters_elect_the_heaviest_move(self):
        # --voters: every metric names a move and the heaviest move is played.
        # At the initial position the ballots are deterministic: pe and fa both
        # name c2c3, so c2c3 is elected with weight 2 and the info line lists
        # the supporting voters.
        engine = Path(__file__).with_name("chessy")
        if not engine.exists():
            self.skipTest("build chessy first")
        env = os.environ.copy()
        env.update({"CHESSY_MEM": "none", "CHESSY_BOOK": "none", "CHESSY_FOREST": "none",
                    "CHESSY_PERHAPS": "none", "CHESSY_BOOK_OFF": "1"})
        out = subprocess.run([str(engine), "--voters"], env=env, check=True,
                             input="position startpos\ngo\nquit\n",
                             capture_output=True, text=True).stdout
        self.assertIn("bestmove c2c3", out)
        self.assertIn("voters=pe(w1)+fa(w1)", out)

    def test_mirror_rule_shifts_the_vote_to_predicting_voters(self):
        # --mirror-rule: the opponent's played moves are replayed and every
        # voter that would have named them gains weight.  After 1.e2e4 only the
        # max-legal-moves voter predicted the opening (its startpos ballot is
        # e2e4), so it weighs one and every voter that missed it weighs zero;
        # without the flag every voter weighs one.
        engine = Path(__file__).with_name("chessy")
        if not engine.exists():
            self.skipTest("build chessy first")
        env = os.environ.copy()
        env.update({"CHESSY_MEM": "none", "CHESSY_BOOK": "none", "CHESSY_FOREST": "none",
                    "CHESSY_PERHAPS": "none", "CHESSY_BOOK_OFF": "1"})
        out = subprocess.run([str(engine), "--voters", "--mirror-rule"], env=env, check=True,
                             input="position startpos moves e2e4\ngo\nquit\n",
                             capture_output=True, text=True).stdout
        self.assertIn("voters=pe(w0)+mlm(w1)", out)
        out = subprocess.run([str(engine), "--voters"], env=env, check=True,
                             input="position startpos moves e2e4\ngo\nquit\n",
                             capture_output=True, text=True).stdout
        self.assertIn("voters=pe(w1)+mlm(w1)", out)
        self.assertNotIn("(w0)", out)

    def test_voters_and_mirror_rule_with_threads(self):
        # --threads: parallel ballots and mirror-rule replay elect the same move
        # and keep the same weights as the single-threaded path.
        engine = Path(__file__).with_name("chessy")
        if not engine.exists():
            self.skipTest("build chessy first")
        env = os.environ.copy()
        env.update({"CHESSY_MEM": "none", "CHESSY_BOOK": "none", "CHESSY_FOREST": "none",
                    "CHESSY_PERHAPS": "none", "CHESSY_BOOK_OFF": "1"})
        for flags, pos, expect in [
            (["--voters"], "position startpos", "voters=pe(w1)+fa(w1)"),
            (["--voters", "--mirror-rule"], "position startpos", "voters=pe(w1)+fa(w1)"),
            (["--voters", "--mirror-rule"], "position startpos moves e2e4", "voters=pe(w0)+mlm(w1)"),
        ]:
            lines = []
            for nt in ("1", "4"):
                out = subprocess.run([str(engine), "--threads", nt, *flags], env=env, check=True,
                                     input=pos + "\ngo\nquit\n", capture_output=True, text=True).stdout
                self.assertIn(expect, out)
                lines.append([l for l in out.splitlines() if l.startswith("bestmove")])
            self.assertEqual(lines[0], lines[1])

    def test_mirror_rule_without_hits_keeps_equal_weights(self):
        # Until the first hit every voter weighs one: after an opening move no
        # voter predicted (a2a3) nobody is ranked an expert yet.
        engine = Path(__file__).with_name("chessy")
        if not engine.exists():
            self.skipTest("build chessy first")
        env = os.environ.copy()
        env.update({"CHESSY_MEM": "none", "CHESSY_BOOK": "none", "CHESSY_FOREST": "none",
                    "CHESSY_PERHAPS": "none", "CHESSY_BOOK_OFF": "1"})
        out = subprocess.run([str(engine), "--voters", "--mirror-rule"], env=env, check=True,
                             input="position startpos moves a2a3\ngo\nquit\n",
                             capture_output=True, text=True).stdout
        self.assertIn("bestmove", out)
        self.assertNotIn("(w0)", out)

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
