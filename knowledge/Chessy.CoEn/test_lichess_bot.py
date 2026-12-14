import os
import tempfile
import unittest

import lichess_bot


class OpponentPrefixTests(unittest.TestCase):
    def test_each_color_uses_its_own_prefix(self):
        self.assertEqual(lichess_bot.selected_prefix_color("black"), "black")
        self.assertEqual(lichess_bot.selected_prefix_color("white"), "white")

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

    def test_loss_replaces_saved_line_even_when_shorter(self):
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "prefixes.json")
            original = ["e2e4", "e7e5", "g1f3"]
            replacement = ["d2d4"]
            self.assertTrue(lichess_bot.save_losing_prefix(path, "white", original))
            self.assertTrue(lichess_bot.save_losing_prefix(path, "white", replacement))
            self.assertEqual(lichess_bot.load_opponent_prefix(path, "white"), replacement)


if __name__ == "__main__":
    unittest.main()
