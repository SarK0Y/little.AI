import os
import tempfile
import unittest

import lichess_bot


class OpponentPrefixTests(unittest.TestCase):
    def test_prefixes_are_separate_by_opponent_and_color(self):
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "prefixes.json")
            white = ["e2e4", "e7e5", "g1f3"]
            black = ["d2d4", "d7d5"]
            lichess_bot.save_longest_opponent_prefix(path, "opponent-a", "white", white)
            lichess_bot.save_longest_opponent_prefix(path, "opponent-a", "black", black)
            lichess_bot.save_longest_opponent_prefix(path, "opponent-b", "white", ["c2c4"])

            self.assertEqual(lichess_bot.load_opponent_prefix(path, "opponent-a", "white"), white)
            self.assertEqual(lichess_bot.load_opponent_prefix(path, "opponent-a", "black"), black)
            self.assertEqual(lichess_bot.load_opponent_prefix(path, "opponent-b", "white"), ["c2c4"])
            self.assertEqual(lichess_bot.load_opponent_prefix(path, "opponent-b", "black"), [])

    def test_only_a_longer_line_replaces_the_saved_variant(self):
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "prefixes.json")
            original = ["e2e4", "e7e5", "g1f3"]
            longer = original + ["b8c6"]
            self.assertTrue(lichess_bot.save_longest_opponent_prefix(path, "opponent", "white", original))
            self.assertFalse(lichess_bot.save_longest_opponent_prefix(path, "opponent", "white", ["d2d4"]))
            self.assertFalse(lichess_bot.save_longest_opponent_prefix(path, "opponent", "white", original))
            self.assertTrue(lichess_bot.save_longest_opponent_prefix(path, "opponent", "white", longer))
            self.assertEqual(lichess_bot.load_opponent_prefix(path, "opponent", "white"), longer)


if __name__ == "__main__":
    unittest.main()
