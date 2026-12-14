CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra

all: chessy perft

chessy: FORCE chess.c coen.c chessy.c chess.h coen.h kaa/seed.rules kaa/instincts/00-exact-prefix.md kaa/instincts/01-prefix.md kaa/instincts/02-pkt.md kaa/instincts/03-ap.md kaa/instincts/04-ic.md
	$(CC) $(CFLAGS) -o $@ chess.c coen.c chessy.c

perft: chess.c perft_main.c chess.h
	$(CC) $(CFLAGS) -o $@ chess.c perft_main.c

test: all
	python3 -m unittest -v test_lichess_bot.py
	@test "$$(./perft 4)" = 197281 && echo "perft startpos d4 ok"
	@test "$$(./perft 3 'r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1')" = 97862 && echo "perft kiwipete d3 ok"
	@test "$$(./perft 4 '8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1')" = 43238 && echo "perft pos3 d4 ok"
	@test "$$(./perft 3 'r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1')" = 9467 && echo "perft pos4 d3 ok"
	@test "$$(./perft 3 'rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8')" = 62379 && echo "perft pos5 d3 ok"
	@test "$$(CHESSY_MEM=none CHESSY_BOOK=none ./chessy bestmove)" = d2d4 && echo "IC instinct active"
	@test "$$(CHESSY_MEM=none CHESSY_BOOK=none CHESSY_OPPONENT_PREFIX='e2e4 e7e5' ./chessy bestmove)" = e2e4 && echo "EXACT_PREFIX hard override active"
	@test "$$(CHESSY_MEM=none CHESSY_BOOK=none CHESSY_OPPONENT_PREFIX='e2e4 e7e5' ./chessy --atom-off EXACT_PREFIX bestmove)" = d2d4 && echo "EXACT_PREFIX atom mask active"
	@printf 'position startpos moves e2e4 d7d6\ngo\n' | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_OPPONENT_PREFIX='e2e4 e7e5 g1f3 b8c6' ./chessy | grep -q 'bestmove g1f3' && echo "EXACT_PREFIX hard-forces own next move after opponent deviation"
	@printf 'position startpos moves e2e4\ngo\n' | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_OPPONENT_PREFIX='e2e4 e7e5 g1f3' ./chessy | grep -q 'bestmove e7e5' && echo "EXACT_PREFIX black-side ply indexing"
	@printf 'position startpos moves e2e4 e7e5\ngo\n' | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_OPPONENT_PREFIX='e2e4 d7d5 e4d5' ./chessy | grep -vq 'bestmove e4d5' && echo "EXACT_PREFIX falls back when scheduled move is illegal"
	@printf 'position startpos moves e2e4 d7d6 g1f3\ngo\n' | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_OPPONENT_PREFIX='e2e4 e7e5 g1f3 b8c6' ./chessy | grep -q 'bestmove b8c6' && echo "EXACT_PREFIX advances by ply"
	@test "$$(CHESSY_MEM=none CHESSY_BOOK=none ./chessy --atom-off IC bestmove)" != d2d4 && echo "IC atom mask active"
	@CHESSY_MEM=none CHESSY_BOOK=none ./chessy explain '4k3/8/8/5p2/4n3/2R5/8/4K3 w - - 0 1' | grep -q PKT && echo "PKT instinct active"
	CHESSY_MEM=none CHESSY_BOOK=none ./chessy vsrandom 20

clean:
	rm -f chessy perft

FORCE:
.PHONY: all test clean FORCE
