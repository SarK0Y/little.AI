#!/usr/bin/env python3
"""Loss and time of Chessy's search per depth and horizon metric.

usage: depths.py GAMES_DIR CHESSY_DIR [--positions N] [--max-depth D] [--budget SEC]
Results are cached in depths.jsonl, so run it again to continue.
"""
import argparse, glob, json, os, random, subprocess, time, chess, chess.engine

METRICS = {"material": [], "MLM": ["--max-legal-moves"], "Q": ["--q-mobility"],
           "GPP": ["--good-positional-pressure"]}

def load(folder, sf, limit, n):
    """Chessy's turns from move 5 on, undecided and not forced."""
    pos = []
    for path in sorted(glob.glob(os.path.join(folder, "**/*.game"), recursive=True)):
        if "__MACOSX" in path:
            continue
        f = open(path).read().split()
        colour = next((t.split("=")[1] for t in f if t.startswith("@chessy=")), None)
        if not colour:
            continue
        b = chess.Board()
        for u in (t for t in f[1:] if t[0] != "@"):
            if b.ply() >= 8 and b.turn == (colour == "white"):
                pos.append(b.copy())
            b.push_uci(u)
    random.Random(1).shuffle(pos)
    out = []
    for b in pos:
        best = score(sf, limit, b)
        if abs(best) <= 300 and b.legal_moves.count() > 1:
            sharp = b.is_check() or (b.move_stack and len(b.move_stack) and was_capture(b))
            out.append((b.fen(), best, bool(sharp)))
            if len(out) == n:
                break
    return out

def was_capture(b):
    last = b.pop(); hit = b.is_capture(last); b.push(last)
    return hit

def score(sf, limit, b, move=None):
    info = sf.analyse(b, limit, root_moves=[move] if move else None)
    return max(-1000, min(1000, info["score"].pov(b.turn).score(mate_score=10000)))

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("games"); ap.add_argument("chessy_dir")
    ap.add_argument("--engine", default="/usr/games/stockfish")
    ap.add_argument("--positions", type=int, default=200)
    ap.add_argument("--max-depth", type=int, default=5)
    ap.add_argument("--budget", type=float, default=1e9)
    a = ap.parse_args()
    start = time.time()
    sf = chess.engine.SimpleEngine.popen_uci(a.engine)
    limit = chess.engine.Limit(depth=10)
    cache = f"depths-{a.positions}.positions.json"
    if os.path.exists(cache):
        positions = json.load(open(cache))
    else:
        positions = load(a.games, sf, limit, a.positions)
        json.dump(positions, open(cache, "w"))
    done = {}
    if os.path.exists("depths.jsonl"):
        for line in open("depths.jsonl"):
            r = json.loads(line)
            done[r["m"], r["d"], r["fen"]] = r
    env = dict(os.environ, CHESSY_POLICY="bf", CHESSY_SMALL="256", CHESSY_NODES="2000000000",
               CHESSY_MEM="none", CHESSY_BOOK="none", CHESSY_PERHAPS="none", CHESSY_SEED="0")
    out = open("depths.jsonl", "a")
    for d in range(1, a.max_depth + 1):
        for fen, best, sharp in positions:
            for m, flags in METRICS.items():
                if (m, d, fen) in done:
                    continue
                if time.time() - start > a.budget:
                    break
                t = time.time()
                move = subprocess.run(["./chessy", *flags, "--depth", str(d), "bestmove", fen], cwd=a.chessy_dir,
                                      env=env, capture_output=True, text=True, timeout=200).stdout.split()[-1]
                t = time.time() - t
                b = chess.Board(fen)
                loss = max(0, best - score(sf, limit, b, chess.Move.from_uci(move)))
                r = dict(m=m, d=d, fen=fen, loss=loss, t=t, sharp=sharp)
                done[m, d, fen] = r
                out.write(json.dumps(r) + "\n"); out.flush()
    sf.quit()
    for d in range(1, a.max_depth + 1):
        for m in METRICS:
            v = [done[m, d, f] for f, _, _ in positions if (m, d, f) in done]
            if not v:
                continue
            mean = lambda x: sum(x) / len(x) if x else float("nan")
            base = [v_["loss"] - done["material", d, v_["fen"]]["loss"] for v_ in v
                    if ("material", d, v_["fen"]) in done]
            md = mean(base)
            ci = 1.96 * (sum((x - md) ** 2 for x in base) / max(1, len(base) - 1) / max(1, len(base))) ** 0.5
            print(f"d{d} {m:8s} n={len(v):3d} loss {mean([r['loss'] for r in v]):6.1f} "
                  f"vs material {md:+6.1f}+/-{ci:4.1f}  blunders {100 * mean([r['loss'] > 200 for r in v]):4.1f}% "
                  f"quiet {mean([r['loss'] for r in v if not r['sharp']]):6.1f} "
                  f"sharp {mean([r['loss'] for r in v if r['sharp']]):6.1f}  "
                  f"{mean([r['t'] for r in v]):6.3f}s")

if __name__ == "__main__":
    main()
