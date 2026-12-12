#!/usr/bin/env python3
"""match.py - play two UCI engines against each other (needs: pip install chess).
usage: match.py ENGINE_A ENGINE_B GAMES   (A plays white in even games)
Chessy's CHESSY_SEED=<game number> varies its choices between games; CHESSY_MEM=none keeps it stateless."""
import sys, os, chess, chess.engine

def main():
    a, b, games = sys.argv[1], sys.argv[2], int(sys.argv[3])
    score = {"A": 0.0, "B": 0.0}; tally = [0, 0, 0]
    for g in range(games):
        env = dict(os.environ, CHESSY_MEM="none", CHESSY_SEED=str(g + 1))
        ea = chess.engine.SimpleEngine.popen_uci(a, env=env)
        eb = chess.engine.SimpleEngine.popen_uci(b, env=env)
        board = chess.Board(); a_white = g % 2 == 0
        while not board.is_game_over(claim_draw=True) and board.fullmove_number < 200:
            eng = ea if (board.turn == chess.WHITE) == a_white else eb
            board.push(eng.play(board, chess.engine.Limit(time=0.1)).move)
        ea.quit(); eb.quit()
        res = board.result(claim_draw=True)
        if res == "*": res = "1/2-1/2"
        pa = {"1-0": 1.0 if a_white else 0.0, "0-1": 0.0 if a_white else 1.0, "1/2-1/2": 0.5}[res]
        score["A"] += pa; score["B"] += 1 - pa; tally[0 if pa == 1 else 2 if pa == 0 else 1] += 1
    print(f"A +{tally[0]} ={tally[1]} -{tally[2]}   A {score['A']} - B {score['B']}  ({games} games)")
main()
