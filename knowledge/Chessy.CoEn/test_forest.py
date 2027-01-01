import os
import sqlite3
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

import forest

WORKSPACE = Path(__file__).resolve().parent


def write_perhaps_db(path, rows):
    """rows: iterable of (side, result, observations, moves_list)."""
    path = Path(path)
    con = sqlite3.connect(str(path))
    try:
        con.execute(forest.SCHEMA)
        con.executemany(
            "INSERT INTO perhaps (side, result, observations, length, moves, source) "
            "VALUES (?, ?, ?, ?, ?, 'test')",
            [(s, r, o, len(m), forest.pack_moves(m)) for s, r, o, m in rows],
        )
        con.commit()
    finally:
        con.close()
    return path


def engine_env(perhaps="none"):
    env = os.environ.copy()
    env.pop("CHESSY_FOREST", None)
    env.update({
        "CHESSY_MEM": "none",
        "CHESSY_BOOK": "none",
        "CHESSY_KICK": "none",
        "CHESSY_PERHAPS": str(perhaps),
        "CHESSY_SEED": "0",
    })
    return env


def run_engine(args, moves=None, env=None, fen=None):
    engine = WORKSPACE / "chessy"
    pos = f"position startpos moves {moves}\n" if moves is not None else (
        f"position fen {fen}\n" if fen else "position startpos\n")
    proc = subprocess.run(
        [str(engine), *args],
        input=f"{pos}go\nquit\n",
        env=env or engine_env(),
        check=True,
        capture_output=True,
        text=True,
        timeout=60,
    )
    return proc.stdout


class ForestTests(unittest.TestCase):
    def tmp_dir(self):
        return tempfile.TemporaryDirectory(dir=WORKSPACE)

    def add_args(self, root, games, **kw):
        return type("Args", (), {
            "forest": str(root),
            "games": [str(g) for g in games],
            "chessy_name": "chessy",
            "max_db_bytes": kw.get("max_db_bytes", forest.MAX_DB_BYTES),
        })()

    def test_pack_unpack_moves_roundtrip(self):
        moves = ["a2a4", "h7h5", "b7a8n", "b7a8b", "b7a8r", "b7a8q",
                 "g2h1n", "g2h1b", "g2h1r", "g2h1q", "e1g1"]
        blob = forest.pack_moves(moves)
        self.assertEqual(len(blob), 2 * len(moves))
        self.assertEqual(forest.unpack_moves(blob), moves)
        self.assertEqual(forest.unpack_moves(b""), [])

    def test_parse_recorded_results_and_branch_metadata(self):
        self.assertEqual(forest.parse_game_line("1-0 @12 @chessy=black e2e4 e7e5"),
                         ("white", ["e2e4", "e7e5"], "black"))
        self.assertEqual(forest.parse_game_line("0-1 e2e4 e7e5"),
                         ("black", ["e2e4", "e7e5"], None))
        self.assertEqual(forest.parse_game_line("1/2 e2e4 e7e5"),
                         ("draw", ["e2e4", "e7e5"], None))
        self.assertIsNone(forest.parse_game_line("* e2e4"))

    def test_engine_records_chessy_color_metadata(self):
        engine = WORKSPACE / "chessy"
        if not engine.exists():
            self.skipTest("build chessy first")
        with self.tmp_dir() as tmp:
            env = engine_env("none")
            env.update({"CHESSY_RECORDING_DIR": tmp, "CHESSY_GAME_ID": "forest-meta-test",
                        "CHESSY_GAME_COLOR": "black", "CHESSY_BOOK_OFF": "1"})
            subprocess.run([str(engine), "selfplay", "1"], env=env, check=True,
                           stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True, timeout=60)
            record = Path(tmp) / "forest-meta-test.game"
            self.assertTrue(record.exists())
            parsed = forest.parse_game_line(record.read_text(encoding="utf-8").strip())
            self.assertIsNotNone(parsed)
            self.assertEqual(parsed[2], "black")

    def test_perhaps_records_opponent_wins_and_both_draw_sides(self):
        # Perhaps holds the games Chessy did not win: a loss is the opponent's
        # winning line, a draw is kept for both sides, a Chessy win is skipped.
        with self.tmp_dir() as tmp:
            root = Path(tmp) / "forest"
            games = Path(tmp)
            (games / "draw.game").write_text("1/2 @chessy=white e2e4 e7e5\n", encoding="utf-8")
            (games / "loss.game").write_text("0-1 @chessy=white e2e4 e7e5\n", encoding="utf-8")
            (games / "win.game").write_text("1-0 @chessy=white d2d4 d7d5\n", encoding="utf-8")
            self.assertEqual(forest.add(self.add_args(root, [
                games / "draw.game", games / "loss.game", games / "win.game"])), 0)
            rows = list(forest.iter_perhaps_rows(root))
            self.assertEqual(len(rows), 3)
            by_key = {(s, r): (o, forest.unpack_moves(b)) for s, r, o, b, _ in rows}
            self.assertEqual(set(by_key), {("black", "win"), ("white", "draw"), ("black", "draw")})
            for obs, moves in by_key.values():
                self.assertEqual(moves, ["e2e4", "e7e5"])
                self.assertEqual(obs, 1)
            # No legacy JSON or TSV files are written.
            self.assertFalse((root / "perhaps/prefixes.json").exists())
            self.assertFalse((root / "prefixes/stable.tsv").exists())

    def test_perhaps_prefix_length_equals_whole_game_length_and_show(self):
        with self.tmp_dir() as tmp:
            root = Path(tmp) / "forest"
            record = Path(tmp) / "loss.game"
            record.write_text("0-1 @chessy=white e2e4 e7e5 g1f3 b8c6 f1c4\n", encoding="utf-8")
            self.assertEqual(forest.add(self.add_args(root, [record])), 0)
            rows = list(forest.iter_perhaps_rows(root))
            self.assertEqual(len(rows), 1)
            side, result, obs, blob, _ = rows[0]
            self.assertEqual((side, result, obs), ("black", "win", 1))
            self.assertEqual(len(blob) // 2, 5)
            self.assertEqual(forest.unpack_moves(blob),
                             ["e2e4", "e7e5", "g1f3", "b8c6", "f1c4"])
            con = sqlite3.connect(str(next((root / "perhaps").glob("*.db"))))
            length = con.execute("SELECT length FROM perhaps").fetchone()[0]
            con.close()
            self.assertEqual(length, 5)
            proc = subprocess.run(
                [str(WORKSPACE / "forest.py"), "--forest", str(root), "show", "--limit", "5"],
                capture_output=True, text=True)
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertIn("perhaps: 1", proc.stdout)
            self.assertIn("side=black result=win seen=1 length=5 e2e4 e7e5 g1f3 b8c6 f1c4", proc.stdout)

    def test_add_appends_as_is_and_counts_repeated_observations(self):
        with self.tmp_dir() as tmp:
            root = Path(tmp) / "forest"
            record = Path(tmp) / "game.game"
            record.write_text("0-1 @chessy=white e2e4 e7e5 g1f3\n", encoding="utf-8")
            self.assertEqual(forest.add(self.add_args(root, [record])), 0)
            self.assertEqual(forest.add(self.add_args(root, [record])), 0)
            won = Path(tmp) / "won.game"
            won.write_text("1-0 @chessy=white d2d4 d7d5\n", encoding="utf-8")
            self.assertEqual(forest.add(self.add_args(root, [won])), 0)
            rows = list(forest.iter_perhaps_rows(root))
            self.assertEqual(len(rows), 1)
            self.assertEqual((rows[0][0], rows[0][1], rows[0][2]), ("black", "win", 2))

            cli_root = Path(tmp) / "cli-forest"
            proc = subprocess.run(
                [str(WORKSPACE / "forest.py"), "--forest", str(cli_root), "add", str(record)],
                text=True, capture_output=True)
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertEqual(len(list((cli_root / "perhaps").glob("perhaps-*.db"))), 1)
            self.assertEqual(len(list(forest.iter_perhaps_rows(cli_root))), 1)

    def test_shard_writer_rotates_caps_and_merges_in_original_shard(self):
        with self.tmp_dir() as tmp:
            root = Path(tmp)
            with self.assertRaises(ValueError):
                forest.ShardWriter(root / "bad", max_db_bytes=8192)

            rows = []
            for i in range(120):
                mvs = ["g1f3", "g8f6"] * (i + 1) + ["e2e4"] * (i % 7)
                rows.append(("white", "win", 1, forest.pack_moves(mvs), f"src{i}"))
            writer = forest.ShardWriter(root, max_db_bytes=16384)
            self.assertEqual(writer.add_rows(rows), 120)
            dbs = sorted((root / "perhaps").glob("perhaps-*.db"))
            self.assertGreater(len(dbs), 1)
            for db in dbs:
                self.assertLessEqual(db.stat().st_size, 16384)
            self.assertEqual(len(list(forest.iter_perhaps_rows(root))), 120)

            # Re-adding stored rows (via point lookup, few uncached keys) updates
            # them in place in whichever shard holds them; no new shard is made.
            writer2 = forest.ShardWriter(root, max_db_bytes=16384)
            writer2.add_rows([
                (rows[0][0], rows[0][1], 5, rows[0][3], "again"),
                (rows[-1][0], rows[-1][1], 5, rows[-1][3], "again"),
            ])
            self.assertEqual(sorted((root / "perhaps").glob("perhaps-*.db")), dbs)
            all_rows = list(forest.iter_perhaps_rows(root))
            self.assertEqual(len(all_rows), 120)
            self.assertEqual([o for _, _, o, b, _ in all_rows if b == rows[0][3]], [6])
            self.assertEqual([o for _, _, o, b, _ in all_rows if b == rows[-1][3]], [6])

            # Appending to a roomy single shard does not create extra files.
            roomy = root / "roomy"
            w = forest.ShardWriter(roomy, max_db_bytes=1_000_000)
            w.add_rows([("white", "win", 1, forest.pack_moves(["e2e4"]), "a")])
            w.add_rows([("black", "win", 1, forest.pack_moves(["e2e4"]), "b")])
            self.assertEqual(len(list((roomy / "perhaps").glob("*.db"))), 1)
            self.assertEqual(len(list(forest.iter_perhaps_rows(roomy))), 2)

            # A row that cannot fit in an empty shard raises ValueError.
            wtiny = forest.ShardWriter(root / "tiny", max_db_bytes=16384)
            with self.assertRaises(ValueError):
                wtiny.add_rows([("white", "win", 1, b"\x00\x00" * 100000, "big")])

    @unittest.skipUnless(os.environ.get("PGN_EXTRACT") or forest.PGN_EXTRACT.is_file(),
                         "pgn-extract is not built")
    def test_add_imports_pgn_games_via_pgn_extract(self):
        with self.tmp_dir() as tmp:
            root = Path(tmp)
            pgn = root / "games.pgn"
            pgn.write_text('[Event "a"]\n[White "Chessy"]\n[Result "0-1"]\n\n'
                           "1. d4 d5 {c} 2. c4 (2. Nf3 Nf6) e6 3. Nc3 Nf6 4. Bg5 Be7 0-1\n\n"
                           '[Event "b"]\n[White "Chessy"]\n[Result "1-0"]\n\n'
                           "1. e4 e5 $1 2. Nf3 Nc6 3. Bb5 a6 1-0\n\n"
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
            self.assertEqual(forest.add(self.add_args(root / "forest", [pgn])), 0)
            rows = list(forest.iter_perhaps_rows(root / "forest"))
            self.assertEqual(sorted((s, r, forest.unpack_moves(b)[:2], o)
                                    for s, r, o, b, _ in rows),
                             [("black", "draw", ["g1f3", "g8f6"], 1),
                              ("black", "win", ["d2d4", "d7d5"], 1),
                              ("white", "draw", ["g1f3", "g8f6"], 1)])
            broken = root / "broken.pgn"
            broken.write_text('[Event "x"]\n\n1. e4 e5 2. Ke3 Qh4+ 1-0\n', encoding="utf-8")
            self.assertEqual(forest.add(self.add_args(root / "forest", [broken])), 1)
            self.assertEqual(len(list(forest.iter_perhaps_rows(root / "forest"))), 3)

    @unittest.skipUnless(os.environ.get("PGN_EXTRACT") or forest.PGN_EXTRACT.is_file(),
                         "pgn-extract is not built")
    def test_pgn_promotion_moves_use_engine_uci_case(self):
        with self.tmp_dir() as tmp:
            path = Path(tmp) / "promo.pgn"
            path.write_text('[Result "1-0"]\n\n'
                            "1. a4 h5 2. a5 h4 3. a6 h3 4. axb7 hxg2 5. bxa8=Q gxh1=Q 1-0\n",
                            encoding="utf-8")
            got = forest.records_from_pgn([path])
            self.assertEqual(len(got), 1)
            self.assertIn("b7a8q", got[0]["moves"])
            self.assertIn("g2h1q", got[0]["moves"])

    def test_decode_scid_blob_and_synthetic_import_scid(self):
        # e2e4, e7e5 (both pidx 12, code 15); g1f3 (knight idx 6, code 7);
        # g8f6 (black knight idx 6, code 1); f1b5 (bishop idx 5, code 9);
        # f8b4 (black bishop idx 5, code 1); b1c3 (knight idx 2, code 8);
        # b8c6 (black knight idx 2, code 2).
        e4, e5, nf3, nf6 = (12 << 4) | 15, (12 << 4) | 15, (6 << 4) | 7, (6 << 4) | 1
        e8_ply = [e4, e5, nf3, nf6, (5 << 4) | 9, (5 << 4) | 1, (2 << 4) | 8, (2 << 4) | 2]

        def blob_of(codes, extra=()):
            return bytes([0, 0, *codes, *extra, 15])

        # Variation (13..14) is skipped, NAG (11 + byte) and comment marker (12) ignored.
        varied = blob_of([e4], extra=(13, (11 << 4) | 15, 14, e5, 11, 1, 12))
        codes = forest.decode_scid_blob(varied)
        self.assertEqual(forest.unpack_moves(struct.pack(f"<{len(codes)}H", *codes)),
                         ["e2e4", "e7e5"])
        with self.assertRaises(ValueError):
            forest.decode_scid_blob(bytes([0, 0]))  # no END_GAME

        games = [
            (4, 1, blob_of([e4, e5, nf3, nf6])),          # g0: 1-0, 4 plies
            (8, 3, blob_of(e8_ply)),                       # g1: draw, 8 plies
            (6, 2, blob_of([e4, e5, nf3, nf6, (5 << 4) | 9, (5 << 4) | 1])),  # g2: 0-1, 6 plies
            (12, 1, blob_of([e4, e5])),                    # g3: header claims 12, blob has 2 -> skipped
        ]
        with self.tmp_dir() as tmp:
            d = Path(tmp)
            sg = bytearray()
            recs = bytearray()
            for nm, res, blob in games:
                off = len(sg)
                sg.extend(blob)
                r = bytearray(47)
                r[0:4] = off.to_bytes(4, "big")
                r[4:6] = len(blob).to_bytes(2, "big")
                r[21] = res << 4
                r[37] = nm & 0x3F
                r[38] = ((nm >> 8) & 0x3F) << 6
                recs.extend(r)
            hdr = bytearray(182)
            hdr[:7] = b"Scid.si"
            hdr[14:17] = len(games).to_bytes(3, "big")
            (d / "Synth.si4").write_bytes(bytes(hdr) + bytes(recs))
            (d / "Synth.sg4").write_bytes(bytes(sg))

            selected = forest.scid_select_longest(d / "Synth.si4", 3)
            self.assertEqual([t[0] for t in selected], [3, 1, 2])
            self.assertEqual([t[3] for t in selected], [12, 8, 6])

            args = type("Args", (), {"forest": str(d / "forest"), "dir": str(d),
                                     "name": "Synth", "count": 3, "max_db_bytes": None})()
            self.assertEqual(forest.import_scid(args), 0)
            rows = sorted((s, r, forest.unpack_moves(b)) for s, r, o, b, _ in
                          forest.iter_perhaps_rows(d / "forest"))
            self.assertEqual(rows, [
                ("black", "draw", ["e2e4", "e7e5", "g1f3", "g8f6", "f1b5", "f8b4", "b1c3", "b8c6"]),
                ("black", "win", ["e2e4", "e7e5", "g1f3", "g8f6", "f1b5", "f8b4"]),
                ("white", "draw", ["e2e4", "e7e5", "g1f3", "g8f6", "f1b5", "f8b4", "b1c3", "b8c6"]),
            ])
            # White's 1-0 game (g0) was outside count=3, and corrupt g3 added nothing.

    def test_engine_follows_sqlite_perhaps_from_file_and_shard_dir(self):
        engine = WORKSPACE / "chessy"
        if not engine.exists():
            self.skipTest("build chessy first")
        with self.tmp_dir() as tmp:
            db1 = write_perhaps_db(Path(tmp) / "a.db", [
                ("white", "win", 1, ["g1f3", "d7d5", "g2g3"]),
            ])
            out = run_engine(["--no-fa", "--piece-economy", "--prefix-len", "1"], "", env=engine_env(db1))
            self.assertIn("bestmove g1f3", out)
            self.assertIn("piece-economy=prefix(perhaps-won", out)

            # Directory of shards: engine loads every *.db in the directory.
            sdir = Path(tmp) / "shards"
            sdir.mkdir()
            write_perhaps_db(sdir / "perhaps-000.db", [
                ("white", "win", 1, ["b1c3", "d7d5", "g1f3"]),
            ])
            write_perhaps_db(sdir / "perhaps-001.db", [
                ("white", "win", 1, ["g1f3", "d7d5", "d2d4", "g8f6", "c1f4", "c7c6"]),
            ])
            out = run_engine(["--no-fa", "--piece-economy", "--prefix-len", "1"], "b1c3 d7d5",
                             env=engine_env(sdir))
            self.assertIn("bestmove g1f3", out)

    def test_forest_add_to_engine_end_to_end(self):
        engine = WORKSPACE / "chessy"
        if not engine.exists():
            self.skipTest("build chessy first")
        with self.tmp_dir() as tmp:
            root = Path(tmp) / "forest"
            record = Path(tmp) / "game.game"
            record.write_text("1-0 @chessy=black g1f3 d7d5 c2c4\n", encoding="utf-8")
            self.assertEqual(forest.add(self.add_args(root, [record])), 0)
            out = run_engine(["--no-fa", "--piece-economy", "--prefix-len", "1"], "",
                             env=engine_env(root / "perhaps"))
            self.assertIn("bestmove g1f3", out)

    def test_engine_ignores_illegal_rows_and_missing_or_corrupt_db(self):
        engine = WORKSPACE / "chessy"
        if not engine.exists():
            self.skipTest("build chessy first")
        with self.tmp_dir() as tmp:
            db = write_perhaps_db(Path(tmp) / "bad.db", [
                ("white", "win", 9000, ["e2e4", "e2e5"]),
                ("white", "win", 9000, ["g1f3", "d7d5", "f3f7"]),
            ])
            out = run_engine(["--no-fa", "--piece-economy", "--prefix-len", "1", "bestmove"], env=engine_env(db))
            self.assertEqual(out.strip(), "d2d4")
            out = run_engine(["--no-fa", "--piece-economy", "bestmove"],
                             env=engine_env(Path(tmp) / "missing.db"))
            self.assertEqual(out.strip(), "d2d4")
            corrupt = Path(tmp) / "corrupt.db"
            corrupt.write_bytes(b"not a sqlite database at all")
            out = run_engine(["--no-fa", "--piece-economy", "bestmove"], env=engine_env(corrupt))
            self.assertEqual(out.strip(), "d2d4")

    def test_engine_follows_whole_game_perhaps_prefix_deep_into_the_game(self):
        engine = WORKSPACE / "chessy"
        games_file = Path(__file__).with_name("chessy.games")
        if not engine.exists() or not games_file.exists():
            self.skipTest("build chessy and keep chessy.games beside it")
        parsed = forest.parse_game_line(games_file.read_text(encoding="utf-8").splitlines()[0])
        self.assertIsNotNone(parsed)
        moves = parsed[1]
        self.assertGreater(len(moves), 64)
        with self.tmp_dir() as tmp:
            db = write_perhaps_db(Path(tmp) / "deep.db", [("white", "win", 1, moves)])
            played, expected = " ".join(moves[:100]), moves[100]
            out = run_engine(["--no-fa", "--piece-economy"], played, env=engine_env(db))
            self.assertIn(f"bestmove {expected}", out)
            self.assertIn("piece-economy=prefix(perhaps-won", out)

    def test_engine_drops_prefix_shorter_than_new_game_plus_2nd_moment(self):
        # Exact prefix gate 0: the line must still reach new game length + 2
        # plies.  One ply before the recorded line ends, exact-prefix guidance
        # is dropped (a sub-prefix may still guide, exact `prefix` tag must not).
        engine = WORKSPACE / "chessy"
        games_file = Path(__file__).with_name("chessy.games")
        if not engine.exists() or not games_file.exists():
            self.skipTest("build chessy and keep chessy.games beside it")
        parsed = forest.parse_game_line(games_file.read_text(encoding="utf-8").splitlines()[0])
        moves = parsed[1]
        self.assertGreater(len(moves), 64)
        with self.tmp_dir() as tmp:
            db = write_perhaps_db(Path(tmp) / "deep.db", [("white", "win", 1, moves)])
            out = run_engine(["--no-fa", "--piece-economy"], " ".join(moves[:-1]),
                             env=engine_env(db))
            self.assertIn("bestmove", out)
            self.assertNotIn("piece-economy=prefix", out)
            self.assertNotIn("path: piece-economy prefix", out)

    def test_engine_fusion_reenters_a_line_and_no_fusion_turns_it_off(self):
        engine = WORKSPACE / "chessy"
        if not engine.exists():
            self.skipTest("build chessy first")
        with self.tmp_dir() as tmp:
            db = write_perhaps_db(Path(tmp) / "fusion.db", [
                ("white", "win", 1, ["d2d4", "d7d5", "g1f3", "g8f6", "c2c4", "e7e6"])])
            out = run_engine(["--no-fa", "--piece-economy", "--prefix-len", "1"], "g1f3 d7d5",
                             env=engine_env(db))
            self.assertIn("bestmove d2d4", out)
            self.assertIn("piece-economy=fusion(perhaps-won", out)

            out = run_engine(["--no-fa", "--piece-economy", "--prefix-len", "1", "--no-fusion"],
                             "g1f3 d7d5", env=engine_env(db))
            self.assertIn("bestmove", out)
            self.assertNotIn("piece-economy=fusion", out)

    def test_fusion_stands_behind_the_sub_prefix(self):
        engine = WORKSPACE / "chessy"
        if not engine.exists():
            self.skipTest("build chessy first")
        with self.tmp_dir() as tmp:
            db = write_perhaps_db(Path(tmp) / "sub.db", [
                ("white", "win", 1, ["e2e4", "e7e5", "g1f3", "b8c6"])])
            out = run_engine(["--no-fa", "--piece-economy", "--prefix-len", "1"], "e2e4 e7e6",
                             env=engine_env(db))
            self.assertIn("bestmove g1f3", out)
            self.assertIn("piece-economy=sub-prefix(perhaps-won", out)
            self.assertNotIn("piece-economy=fusion", out)

    def test_prefix_len_cuts_off_short_lines_for_prefix_subprefix_and_fusion(self):
        # --prefix-len m (default 100) is a minimum line length: a recorded line
        # with fewer than m plies is too short to contribute a next move, in
        # exact prefix, sub-prefix or fusion alike.  Boundary: nm == m is usable.
        engine = WORKSPACE / "chessy"
        if not engine.exists():
            self.skipTest("build chessy first")
        with self.tmp_dir() as tmp:
            tmp = Path(tmp)
            # Exact prefix: 6-ply line starting 1.Nf3 (piece-economy fallback is d2d4).
            pfx_moves = ["g1f3", "d7d5", "d2d4", "g8f6", "c1f4", "c7c6"]
            pfx_db = write_perhaps_db(tmp / "pfx.db", [("white", "win", 1, pfx_moves)])
            out = run_engine(["--no-fa", "--piece-economy"], "", env=engine_env(pfx_db))
            self.assertIn("bestmove d2d4", out)
            self.assertNotIn("piece-economy=prefix", out)
            why = run_engine(["--no-fa", "--piece-economy", "why"], "", env=engine_env(pfx_db))
            self.assertNotIn("path: piece-economy prefix", why)

            out = run_engine(["--no-fa", "--piece-economy", "--prefix-len", "7"], "",
                             env=engine_env(pfx_db))
            self.assertNotIn("piece-economy=prefix", out)
            out = run_engine(["--no-fa", "--piece-economy", "--prefix-len=6"], "",
                             env=engine_env(pfx_db))
            self.assertIn("bestmove g1f3", out)
            self.assertIn("piece-economy=prefix(perhaps-won", out)

            # Sub-prefix: formation after e2e4 e7e6 matches line slot 1 (g1f3),
            # which only an acceptable (>= m plies) line may supply.
            sub_db = write_perhaps_db(tmp / "sub.db", [
                ("white", "win", 1, ["e2e4", "e7e5", "g1f3", "b8c6"])])
            out = run_engine(["--no-fa", "--piece-economy", "--no-fusion", "--prefix-len", "4"],
                             "e2e4 e7e6", env=engine_env(sub_db))
            self.assertIn("bestmove g1f3", out)
            self.assertIn("piece-economy=sub-prefix(perhaps-won", out)
            for flags in ([], ["--prefix-len", "5"]):
                out = run_engine(["--no-fa", "--piece-economy", "--no-fusion", *flags],
                                 "e2e4 e7e6", env=engine_env(sub_db))
                self.assertNotIn("piece-economy=sub-prefix", out)
                self.assertNotIn("bestmove g1f3", out)

            # Fusion: re-entry into the 6-ply line is refused once it is too short.
            fz_db = write_perhaps_db(tmp / "fz.db", [
                ("white", "win", 1, ["d2d4", "d7d5", "g1f3", "g8f6", "c2c4", "e7e6"])])
            for flags in (["--prefix-len", "6"], ["--prefix-len", "1"]):
                out = run_engine(["--no-fa", "--piece-economy", "--no-sub-prefix", *flags],
                                 "g1f3 d7d5", env=engine_env(fz_db))
                self.assertIn("bestmove d2d4", out)
                self.assertIn("piece-economy=fusion(perhaps-won", out)
            for flags in ([], ["--prefix-len", "7"]):
                out = run_engine(["--no-fa", "--piece-economy", "--no-sub-prefix", *flags],
                                 "g1f3 d7d5", env=engine_env(fz_db))
                self.assertNotIn("piece-economy=fusion", out)

    def test_prefix_len_rejects_non_positive_values(self):
        engine = WORKSPACE / "chessy"
        if not engine.exists():
            self.skipTest("build chessy first")
        for bad in ("0", "-3", "abc", ""):
            proc = subprocess.run([str(engine), "--prefix-len", bad, "bestmove"],
                                  cwd=WORKSPACE, capture_output=True, text=True)
            self.assertEqual(proc.returncode, 2)
            self.assertIn("--prefix-len requires a positive integer", proc.stderr)

    def test_voters_elect_the_heaviest_move(self):
        engine = WORKSPACE / "chessy"
        if not engine.exists():
            self.skipTest("build chessy first")
        env = engine_env("none")
        env["CHESSY_BOOK_OFF"] = "1"
        out = run_engine(["--voters"], None, env=env)
        self.assertIn("bestmove c2c3", out)
        self.assertIn("voters=pe(w1)+fa(w1)", out)

    def test_mirror_rule_shifts_the_vote_to_predicting_voters(self):
        engine = WORKSPACE / "chessy"
        if not engine.exists():
            self.skipTest("build chessy first")
        env = engine_env("none")
        env["CHESSY_BOOK_OFF"] = "1"
        out = run_engine(["--voters", "--mirror-rule"], "e2e4", env=env)
        self.assertIn("voters=pe(w0)+mlm(w1)", out)
        out = run_engine(["--voters"], "e2e4", env=env)
        self.assertIn("voters=pe(w1)+mlm(w1)", out)
        self.assertNotIn("(w0)", out)

    def test_voters_and_mirror_rule_with_threads(self):
        engine = WORKSPACE / "chessy"
        if not engine.exists():
            self.skipTest("build chessy first")
        env = engine_env("none")
        env["CHESSY_BOOK_OFF"] = "1"
        for flags, pos, expect in [
            (["--voters"], "position startpos", "voters=pe(w1)+fa(w1)"),
            (["--voters", "--mirror-rule"], "position startpos", "voters=pe(w1)+fa(w1)"),
            (["--voters", "--mirror-rule"], "position startpos moves e2e4", "voters=pe(w0)+mlm(w1)"),
        ]:
            lines = []
            for nt in ("1", "4"):
                out = subprocess.run([str(engine), "--threads", nt, *flags],
                                     env=env, check=True,
                                     input=pos + "\ngo\nquit\n",
                                     capture_output=True, text=True, timeout=60).stdout
                self.assertIn(expect, out)
                lines.append([l for l in out.splitlines() if l.startswith("bestmove")])
            self.assertEqual(lines[0], lines[1])

    def test_mirror_rule_without_hits_keeps_equal_weights(self):
        engine = WORKSPACE / "chessy"
        if not engine.exists():
            self.skipTest("build chessy first")
        env = engine_env("none")
        env["CHESSY_BOOK_OFF"] = "1"
        out = run_engine(["--voters", "--mirror-rule"], "a2a3", env=env)
        self.assertIn("bestmove", out)
        self.assertNotIn("(w0)", out)


if __name__ == "__main__":
    unittest.main()
