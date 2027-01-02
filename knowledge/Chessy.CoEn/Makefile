CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra
LDFLAGS ?= -pthread          # chessy.c threads its search and archive loaders
ATOM_INSTINCTS := $(wildcard kaa/instincts/atoms/*.md)

all: chessy perft
# ROWS='[[side,result,obs,[uci...]],...]' $(write_perhaps_fixture) writes shard $$tmp.
define write_perhaps_fixture
python3 -c 'import forest,json,sqlite3,sys,os; c=sqlite3.connect(sys.argv[1]); c.execute(forest.SCHEMA); c.executemany("INSERT INTO perhaps VALUES (?,?,?,?,?,?)",[(s,r,o,len(m),forest.pack_moves(m),"test") for s,r,o,m in json.loads(os.environ["ROWS"])]); c.commit(); c.close()' "$$tmp"
endef


chessy: FORCE chess.c coen.c chessy.c chess.h coen.h kaa/seed.rules kaa/instincts/00-exact-prefix.md kaa/instincts/01-prefix.md kaa/instincts/02-pkt.md kaa/instincts/03-ap.md kaa/instincts/04-ic.md $(ATOM_INSTINCTS) kaa/05-good_potential.md
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ chess.c coen.c chessy.c -lsqlite3

perft: chess.c perft_main.c chess.h
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ chess.c perft_main.c

test: all
	$(CC) $(CFLAGS) $(LDFLAGS) -o test_instinct_ply chess.c coen.c test_instinct_ply.c -lsqlite3
	./test_instinct_ply
	$(CC) $(CFLAGS) $(LDFLAGS) -o test_assault chess.c test_assault.c -lsqlite3
	./test_assault
	python3 -m unittest -v test_lichess_bot.py
	python3 -m unittest -v test_forest.py
	python3 -m unittest -v test_decision_log.py
	@test "$$(./perft 4)" = 197281 && echo "perft startpos d4 ok"
	@test "$$(./perft 3 'r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1')" = 97862 && echo "perft kiwipete d3 ok"
	@test "$$(./perft 4 '8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1')" = 43238 && echo "perft pos3 d4 ok"
	@test "$$(./perft 3 'r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1')" = 9467 && echo "perft pos4 d3 ok"
	@test "$$(./perft 3 'rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8')" = 62379 && echo "perft pos5 d3 ok"
	@CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy --depth 3 why | grep -q 'depth <= 3' && echo "--depth N sets search depth"
	@CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy --depth=2 why | grep -q 'depth <= 2' && echo "--depth=N sets search depth"
	@CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_POLICY=bf CHESSY_SMALL=32 ./chessy --no-fa --piece-economy --pe-repeat-cost 32 --depth 1 why | grep -q 'piece-economy: on (repeat cost 32 cp' && echo "piece-economy BF evaluator flag works"
	@CHESSY_MEM=none CHESSY_BOOK=none ./chessy --piece-economy bestmove | grep -qx e2e4 && echo "piece-economy opens on the perhaps-won prefix with minimal moves per piece"
	@CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy -strong-opening 'Italian Game' bestmove | grep -qx e2e4 && echo "named strong opening runs its line from white's side"
	@printf 'position startpos moves e2e4\ngo\nquit\n' | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy -strong-opening 'Italian Game' | grep -q 'bestmove e7e5' && echo "named strong opening runs its line from black's side"
	@CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_KICK=none ./chessy -strong-opening 'Italian Game' why | grep -q 'path: strong-opening (Italian Game): e2e4' && echo "why shows the strong-opening path"
	@printf 'position startpos\ngo\nquit\n' | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy -strong-opening 'Italian Game' | grep -q 'strong-opening=Italian Game' && echo "UCI reports the strong-opening source"
	@test "$$(printf 'position startpos moves d2d4 d7d5\ngo\nquit\n' | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_KICK=none ./chessy -strong-opening "Queen's Gambit" | grep bestmove)" = "bestmove c2c4" && echo "a strong opening may offer material (Queen's Gambit c2c4)"
	@test "$$(printf 'position startpos moves d2d4\ngo\nquit\n' | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_KICK=none ./chessy -strong-opening Italian | grep bestmove)" != "bestmove e7e5" && echo "an opponent deviation leaves the strong opening line"
	@CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_SEED=3 ./chessy -strong-opening why | grep -q 'path: strong-opening (' && echo "the bare flag draws a strong opening at random"
	@test "$$(CHESSY_SEED=11 CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy -strong-opening why 2>/dev/null | grep -o 'path: strong-opening ([^:]*)')" = "$$(CHESSY_SEED=11 CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy -strong-opening why 2>/dev/null | grep -o 'path: strong-opening ([^:]*)')" && echo "CHESSY_SEED makes the random opening repeatable"
	@CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy -strong-opening sicilian bestmove | grep -qx e2e4 && echo "opening names match as case-insensitive unique prefixes"
	@test "$$(CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy -strong-opening Bogus bestmove 2>&1 >/dev/null)" = "chessy: -strong-opening: unknown opening 'Bogus' (available:Italian Game,Ruy Lopez,Scotch Game,Vienna Game,Sicilian Defence,French Defence,Caro-Kann Defence,Pirc Defence,Scandinavian Defence,Queen's Gambit,Slav Defence,King's Indian Defence,Grünfeld Defence,Nimzo-Indian Defence,Queen's Indian Defence,Catalan Opening,English Opening,King's Indian Attack,London System,Réti Opening,Dutch Defence,Petrov Defence)" && test "$$(CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy -strong-opening Bogus bestmove >/dev/null 2>&1; echo $$?)" = 2 && echo "-strong-opening rejects unknown names"
	@test "$$(CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy -strong-opening s bestmove 2>&1 >/dev/null)" = "chessy: -strong-opening: ambiguous opening 's' (available:Italian Game,Ruy Lopez,Scotch Game,Vienna Game,Sicilian Defence,French Defence,Caro-Kann Defence,Pirc Defence,Scandinavian Defence,Queen's Gambit,Slav Defence,King's Indian Defence,Grünfeld Defence,Nimzo-Indian Defence,Queen's Indian Defence,Catalan Opening,English Opening,King's Indian Attack,London System,Réti Opening,Dutch Defence,Petrov Defence)" && echo "-strong-opening rejects ambiguous prefixes"
	@! printf 'position startpos moves g1f3 d7d5 c2c4 g8f6 b2b3 c7c6 c1b2\ngo\nquit\n' | CHESSY_MEM=none CHESSY_BOOK=none ./chessy -strong-opening Réti | grep -q 'strong-opening=' && echo "an exhausted strong opening falls back to the perhaps prefix"
	@CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_KICK=none ./chessy --pawn-1st why | grep -q 'path: pawn-1st: d2d4 (push of the pawn on d2 (support 2/0))' && echo "pawn-1st pushes the lead pawn from the start"
	@test "$$(CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_KICK=none ./chessy --pawn-1st bestmove 'rnbqkbnr/pppppppp/8/3P4/8/8/PPP3PP/RNBQKBNR w KQkq - 0 2')" = c1e3 && echo "build-rear prefers the most mobile rear development"
	@test "$$(CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_KICK=none CHESSY_P1_MOB=0 CHESSY_P1_RULES=0 ./chessy --pawn-1st bestmove 'rnbqkbnr/pppppppp/8/3P4/8/8/PPP3PP/RNBQKBNR w KQkq - 0 2')" = g1f3 && echo "CHESSY_P1_MOB=0 restores the first version's choice"
	@test "$$(CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_KICK=none CHESSY_P1_MOB=0 ./chessy --pawn-1st bestmove 'rnbqkbnr/pppppppp/8/3P4/8/8/PPP3PP/RNBQKBNR w KQkq - 0 2')" = c1e3 && echo "pieces occupy the centre behind the pawns (rule 2)"
	@test "$$(CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_KICK=none ./chessy --pawn-1st bestmove '4kb2/8/3n4/8/2PPP3/8/3N4/R3K2R w - - 0 1')" = c4c5 && test "$$(CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_KICK=none CHESSY_P1_RULES=0 ./chessy --pawn-1st bestmove '4kb2/8/3n4/8/2PPP3/8/3N4/R3K2R w - - 0 1')" = d4d5 && echo "a flank pawn blocks the rival once the centre is occupied (rule 3)"
	@test "$$(printf 'position startpos moves d2d4 g7g5 g1f3 g5g4\ngo\nquit\n' | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_KICK=none ./chessy --pawn-1st | grep bestmove)" = "bestmove f3d2" && test "$$(printf 'position startpos moves d2d4 g7g5 g1f3 g5g4\ngo\nquit\n' | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_KICK=none CHESSY_P1_RULES=0 ./chessy --pawn-1st | grep bestmove)" = "bestmove f3e5" && echo "material concentrates against the rival's last-move breach route (rule 4)"
	@printf 'position startpos\ngo\nquit\n' | CHESSY_MEM=none CHESSY_BOOK=none ./chessy --pawn-1st | grep -q 'bestmove d2d4' && echo "pawn-1st outranks the perhaps prefix (top of the decision stack)"
	@printf 'position startpos\ngo\nquit\n' | CHESSY_MEM=none CHESSY_BOOK=none ./chessy --pawn-1st -strong-opening Italian | grep -q 'bestmove d2d4' && echo "pawn-1st outranks the strong opening too"
	@CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_KICK=none ./chessy --pawn-1st why 'rnbqkbnr/pppppppp/8/3P4/8/8/PPP3PP/RNBQKBNR w KQkq - 0 2' | grep -q 'build-rear of the pawn on d5 (support 1/2, mob 23->29)' && echo "the pawn-1st note reports the mobility gain"
	@test "$$(CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_KICK=none ./chessy --pawn-1st bestmove 'rnbqkbnr/pp1ppppp/2p5/8/3P4/8/PP1B1PPP/R1BQK1NR w KQkq - 0 2')" = d2c3 && echo "pawn-1st pieces stay behind the pawn front (rule 1)"
	@test "$$(CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_KICK=none CHESSY_P1_BACK=0 ./chessy --pawn-1st bestmove 'rnbqkbnr/pp1ppppp/2p5/8/3P4/8/PP1B1PPP/R1BQK1NR w KQkq - 0 2')" = d2b4 && echo "CHESSY_P1_BACK=0 lets the piece cross the front again"
	@test "$$(printf 'position startpos moves d2d4 e7e6\ngo\nquit\n' | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_KICK=none CHESSY_P1_RULES=0 ./chessy --pawn-1st | grep bestmove)" = "bestmove e2e4" && echo "pawn-1st pushes another pawn instead of repeating the same one (rule 2)"
	@test "$$(printf 'position startpos moves d2d4 e7e6\ngo\nquit\n' | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_KICK=none ./chessy --pawn-1st | grep bestmove)" = "bestmove c2c3" && echo "a move that leaves the rival a safe check is refused, the blocking one is played (rule 1)"
	@test "$$(printf 'position startpos moves d2d4 e7e6\ngo\nquit\n' | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_KICK=none CHESSY_P1_REPEAT=0 CHESSY_P1_RULES=0 ./chessy --pawn-1st | grep bestmove)" = "bestmove d4d5" && echo "CHESSY_P1_REPEAT=0 restores the same-pawn repeat"
	@test "$$(printf 'position startpos moves e2e4 e7e5 g1f3 b8c6 f1c4 f7f5\ngo\nquit\n' | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_KICK=none ./chessy -strong-opening Italian | grep bestmove)" = "bestmove e4f5" && echo "the standard attack punishes a loose deviation before the book"
	@test "$$(printf 'position startpos moves e2e4 e7e5 g1f3 d7d5\ngo\nquit\n' | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_KICK=none ./chessy -strong-opening Italian | grep bestmove)" = "bestmove b1c3" && echo "the standard defense answers a real threat before the book"
	@test "$$(printf 'position startpos moves f2f3 e7e5 g2g4\ngo\nquit\n' | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_KICK=none ./chessy -strong-opening Sicilian | grep bestmove)" = "bestmove d8h4" && echo "the standard attack prefers a mate in hand"
	@printf 'position startpos moves e2e4 e7e5 g1f3 b8c6 f1c4 f7f5\ngo\nquit\n' | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_KICK=none ./chessy --piece-economy | grep -q 'bestmove d2d3' && test "$$(printf 'position startpos moves e2e4 e7e5 g1f3 b8c6 f1c4 f7f5\ngo\nquit\n' | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_KICK=none ./chessy --piece-economy -strong-opening Italian | grep bestmove)" = "bestmove e4f5" && echo "the standard attack preempts the perhaps prefix guidance"
	@CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_KICK=none ./chessy -strong-opening Italian why 'rnbqkbnr/ppp2ppp/8/3pp3/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq d6 0 3' | grep -q 'path: strong-opening standard defense (Italian Game): b1c3' && echo "why shows the standard defense path"
	@CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy --no-fa --piece-economy bestmove | grep -qx d2d4 && echo "CHESSY_PERHAPS=none restores the original piece-economy behavior"
	@CHESSY_MEM=none CHESSY_BOOK=none CHESSY_KICK=none ./chessy --no-fa --no-piece-economy bestmove | grep -qx d2d4 && echo "perhaps guidance requires --piece-economy"
	@CHESSY_MEM=none CHESSY_BOOK=none ./chessy --piece-economy why | grep -q 'piece-economy prefix (forest/perhaps, won side, minimal moves per piece)' && echo "why shows the piece-economy prefix path"
	@printf 'position startpos\ngo\n' | CHESSY_MEM=none CHESSY_BOOK=none ./chessy --piece-economy | grep -q 'piece-economy=prefix(perhaps-won, minimal moves per piece)' && echo "UCI reports the perhaps prefix source"
	@tmp=$$(mktemp ./.pe-perhaps.XXXXXX.db); trap 'rm -f "$$tmp"' EXIT; ROWS='[["white","win",10,["e2e4","e7e5","g1f3"]]]' $(write_perhaps_fixture); a=$$(printf 'position startpos moves a2a3\ngo\n' | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_KICK=none CHESSY_PERHAPS=$$tmp ./chessy --no-fa --piece-economy --prefix-len 1 | grep bestmove); b=$$(printf 'position startpos moves a2a3\ngo\n' | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_KICK=none CHESSY_PERHAPS=none ./chessy --no-fa --piece-economy | grep bestmove); test "$$a" = "$$b" && echo "off-prefix positions fall back to the original piece-economy behavior"
	@tmp=$$(mktemp ./.pe-perhaps.XXXXXX.db); trap 'rm -f "$$tmp"' EXIT; ROWS='[["white","win",9000,["b1c3","e7e5","c3d5"]],["white","win",10,["g1f3","e7e5","e2e4"]],["white","draw",5000,["a2a3","e7e5","a3a4"]]]' $(write_perhaps_fixture); test "$$(CHESSY_MEM=none CHESSY_BOOK=none CHESSY_KICK=none CHESSY_PERHAPS=$$tmp ./chessy --piece-economy --prefix-len 1 bestmove)" = g1f3 && echo "piece-economy prefers the least concentrated prefix regardless of observations"
	@tmp=$$(mktemp ./.pe-perhaps.XXXXXX.db); trap 'rm -f "$$tmp"' EXIT; ROWS='[["black","win",9000,["b1c3","e7e6"]],["white","draw",10,["g1f3","d7d5","e2e4"]]]' $(write_perhaps_fixture); test "$$(CHESSY_MEM=none CHESSY_BOOK=none CHESSY_KICK=none CHESSY_PERHAPS=$$tmp ./chessy --piece-economy --prefix-len 1 bestmove)" = g1f3 && echo "piece-economy falls back to draw prefixes without a won one"
	@tmp=$$(mktemp ./.pe-perhaps.XXXXXX.db); trap 'rm -f "$$tmp"' EXIT; ROWS='[["white","win",1,["g1f3","d7d5","d2d4","g8f6","c1f4","c7c6"]]]' $(write_perhaps_fixture); test "$$(printf 'position startpos moves g1f3 d7d5 d2d4 g8f6\ngo\n' | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_KICK=none CHESSY_PERHAPS=$$tmp ./chessy --piece-economy --prefix-len 1 | grep bestmove)" = "bestmove c1f4" && echo "whole-game-length perhaps prefixes keep guiding deep into the game"
	@tmp=$$(mktemp ./.pe-perhaps.XXXXXX.db); trap 'rm -f "$$tmp"' EXIT; ROWS='[["white","win",9000,["e2e4","e2e5"]]]' $(write_perhaps_fixture); test "$$(CHESSY_MEM=none CHESSY_BOOK=none CHESSY_KICK=none CHESSY_PERHAPS=$$tmp ./chessy --no-fa --piece-economy --prefix-len 1 bestmove)" = d2d4 && echo "a prefix that provides an illegal move switches to the original piece-economy behavior"
	@tmp=$$(mktemp ./.pe-perhaps.XXXXXX.db); trap 'rm -f "$$tmp"' EXIT; ROWS='[["white","win",9,["g1f3","d7d5","d2d4","g8f6"]]]' $(write_perhaps_fixture); test "$$(printf 'position startpos moves g1f3 g8f6 f3g1 f6g8\ngo\n' | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_KICK=none CHESSY_PERHAPS=$$tmp ./chessy --no-fa --piece-economy --prefix-len 1 | grep bestmove)" = "bestmove b1c3" && echo "a transposed position outside --tolerance-ratio refuses the prefix move (gate 4)"
	@tmp=$$(mktemp ./.pe-perhaps.XXXXXX.db); trap 'rm -f "$$tmp"' EXIT; ROWS='[["white","win",9,["g1f3","d7d5","d2d4","g8f6"]]]' $(write_perhaps_fixture); test "$$(printf 'position startpos moves g1f3 g8f6 f3g1 f6g8\ngo\n' | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_KICK=none CHESSY_PERHAPS=$$tmp ./chessy --no-fa --piece-economy --prefix-len 1 --tolerance-ratio 0.4 | grep bestmove)" = "bestmove g1f3" && echo "--tolerance-ratio loosens the moves-per-piece gate"
	@test "$$(./chessy --prefix-len 0 bestmove 2>&1 >/dev/null)" = "chessy: --prefix-len requires a positive integer (plies)" && test "$$(./chessy --prefix-len 0 bestmove >/dev/null 2>&1; echo $$?)" = 2 && echo "--prefix-len rejects non-positive lengths"
	@test "$$(./chessy --tolerance-ratio 1.5 bestmove 2>&1 >/dev/null)" = "chessy: --tolerance-ratio requires a float greater than 0 and at most 1" && test "$$(./chessy --tolerance-ratio 1.5 bestmove >/dev/null 2>&1; echo $$?)" = 2 && echo "--tolerance-ratio rejects values outside (0, 1]"
	@CHESSY_DEPTH=4 CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy --depth 2 why | grep -q 'depth <= 2' && echo "--depth overrides CHESSY_DEPTH"
	@! CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy --depth 0 bestmove >/dev/null 2>&1 && echo "--depth rejects invalid values"
	@test "$$(CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy --no-fa bestmove)" = d2d4 && echo "IC instinct active"
	@test "$$(CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_OPPONENT_PREFIX='e2e4 e7e5' ./chessy bestmove)" = e2e4 && echo "EXACT_PREFIX instinct active"
	@test "$$(CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_OPPONENT_PREFIX='e2e4 e7e5' ./chessy --no-fa --atom-off EXACT_PREFIX bestmove)" = d2d4 && echo "EXACT_PREFIX atom mask active"
	@printf 'position startpos moves e2e4 d7d6\ngo\n' | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_OPPONENT_PREFIX='e2e4 e7e5 g1f3 b8c6' ./chessy | grep -q 'bestmove g1f3' && echo "EXACT_PREFIX ignores opponent deviation"
	@printf 'position startpos moves e2e4 d7d6 g1f3\ngo\n' | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_OPPONENT_PREFIX='e2e4 e7e5 g1f3 b8c6' ./chessy | grep -q 'bestmove b8c6' && echo "EXACT_PREFIX advances by ply"
	@test "$$(CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy --no-fa --atom-off IC bestmove)" != d2d4 && echo "IC atom mask active"
	@! CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy explain | grep -q good_potential && echo "good_potential disabled by default"
	@CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy --atom-on good_potential explain | grep -q good_potential && echo "good_potential opt-in re-enable works"
	@d=$$(mktemp -d ./.chessy-flag.XXXXXX); printf "uci\nquit\n" | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy --atom-off IC -recording $$d | grep -q uciok && echo "engine flags coexist with recording option"; rm -rf $$d
	@printf "position startpos moves e2e4 e7e5\ngo\nquit\n" | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy --no-fa | grep -q '^info string Chessy atoms=.* gain=.* loss=.* net=' && echo "UCI chosen-move atom/gain/loss report"
	@! printf "position startpos moves e2e4 e7e5\ngo\nquit\n" | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy --no-fa | grep -q '^bestmove d1' && echo "no early queen sortie after 1.e4 e5"
	@! printf "position startpos moves e2e4 e7e5 g1f3\ngo\nquit\n" | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy --no-fa | grep -q '^bestmove d8' && echo "no early queen sortie after 1.e4 e5 2.Nf3"
	@printf "position startpos moves e2e4 e7e5 f1c4 b8c6 d1h5 g8f6\ngo\nquit\n" | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy | grep -q '^bestmove h5f7' && echo "queen mate preferred over a material grab"
	@test "$$(printf "position startpos moves e2e4 e7e5\ngo\nquit\n" | CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy --no-fa --atom-off queen_w | grep bestmove)" = "bestmove d1h5" && echo "queen_w mask restores the old sortie behavior"
	@tmp=$$(mktemp ./.ic-md.XXXXXX); cp kaa/instincts/04-ic.md $$tmp; trap 'cp $$tmp kaa/instincts/04-ic.md; rm -f $$tmp' EXIT; printf 'attack /\\ good_potential /\\ !no_moves_left /\\ _castle /\\ !move_king\n' > kaa/instincts/04-ic.md; CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy bestmove >/dev/null && echo 'instinct parser accepts general input atoms'
	@CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy explain '4k3/8/8/5p2/4n3/2R5/8/4K3 w - - 0 1' | grep -q PKT && echo "PKT instinct active"
	@CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy explain '7k/8/5KQ1/8/8/8/8/8 w - - 0 1' | grep -q "MATE CHECK AP _castle No_moves_left Move_king" && echo "composite castle / no-moves atoms active"
	@CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy explain '4k3/8/8/4p3/8/8/5N2/4K3 w - - 0 1' | grep -q 'atoms:.*blockade' && echo "blockade detector active"
	@! CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy --atom-off blockade explain '4k3/8/8/4p3/8/8/5N2/4K3 w - - 0 1' | grep -q blockade && echo "blockade atom mask active"
	@CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy explain | grep -q 'atoms:.*clearance' && echo "clearance detector active"
	@! CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy --atom-off clearance explain | grep -q clearance && echo "clearance atom mask active"
	@CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy explain '4k3/8/8/8/8/8/8/4K1N1 w - - 0 1' | grep -q 'atoms:.*mutual' && echo "mutual support detector active"
	@! CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy --atom-off mutual explain '4k3/8/8/8/8/8/8/4K1N1 w - - 0 1' | grep -q mutual && echo "mutual atom mask active"
	@test "$$(CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy bestmove '4k3/8/8/8/8/8/8/4K1N1 w - - 0 1')" = g1f3 && echo "mutual support ranks the king-protecting move first"
	@test "$$(CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy --atom-off mutual bestmove '4k3/8/8/8/8/8/8/4K1N1 w - - 0 1')" = g1h3 && echo "mutual atom mask restores the old preference"
	@test "$$(CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_MUTUAL=0 ./chessy bestmove '4k3/8/8/8/8/8/8/4K1N1 w - - 0 1')" = g1h3 && echo "CHESSY_MUTUAL=0 switches the ranking off"
	@test "$$(CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy bestmove '4k3/8/8/3q4/8/8/8/3RK1N1 w - - 0 1')" = d1d5 && echo "mutual support never overrides material"
	@test "$$(CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy bestmove '4k3/5p2/4n3/8/3N4/8/8/4K3 w - - 0 1')" = d4e6 && echo "AL heavy urgency keeps the fair knight exchange"
	@test "$$(CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy bestmove '4k3/8/8/3p4/8/3P4/8/4K3 w - - 0 1')" = d3d4 && echo "action map: pawn blocks the enemy pawn's push"
	@test "$$(CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy bestmove 'r3k1r1/ppn1ppbp/2q2n2/6N1/3Q4/2N1B3/PPP2PPP/1R2R1K1 b q - 2 16')" = h7h6 && echo "action map: pawn attacks the kill-listed knight (kill asap)"
	@test "$$(CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_ACTIONMAP=0 ./chessy bestmove 'r3k1r1/ppn1ppbp/2q2n2/6N1/3Q4/2N1B3/PPP2PPP/1R2R1K1 b q - 2 16')" = g7h8 && echo "CHESSY_ACTIONMAP=0 restores the old choice"
	@CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_FATAL=1 KAA_RULES=kaa/legacy.rules ./chessy why 'r2qk2r/p4pp1/1pn4p/1b2p3/1b2P3/2K5/PP1BP1PP/R4BNR w kq - 1 17' | grep -q 'FATAL -> NOGO' && echo "fatal checker uses legal recaptures"
	@! CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy explain '1r6/r7/6k1/8/8/8/5PPP/7K w - - 0 1' | grep -q 'atoms:.*mate_threat' && echo "mate_threat silent by default"
	@CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_THREAT=1 ./chessy explain '1r6/r7/6k1/8/8/8/5PPP/7K w - - 0 1' | grep -q 'atoms:.*mate_threat' && echo "mate_threat flags the back-rank mate (h1g1, f-pawn moves)"
	@CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_THREAT=1 ./chessy why '4r3/6k1/b7/8/8/8/5PPP/3Q2K1 w - - 0 1' | grep -q 'mate_threat_checker' && echo "mate_threat_checker reports its verdict in why"
	@test "$$(CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none CHESSY_THREAT=1 ./chessy --no-fa bestmove '4r3/6k1/b7/8/8/8/5PPP/3Q2K1 w - - 0 1')" = g1h1 && echo "mate_threat keeps the queen guarding the back rank"
	@a=$$(CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy --no-fa explain '4r3/6k1/b7/8/8/8/5PPP/3Q2K1 w - - 0 1' | grep -m1 '^d1d6'); b=$$(CHESSY_THREAT=1 CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy --no-fa explain '4r3/6k1/b7/8/8/8/5PPP/3Q2K1 w - - 0 1' | grep -m1 '^d1d6'); echo "$$a" | grep -qv NOGO && echo "$$b" | grep -q NOGO && echo "mate_threat marks the exposed queen sortie NOGO (d1d6)"
	CHESSY_MEM=none CHESSY_BOOK=none CHESSY_PERHAPS=none ./chessy vsrandom 20

clean:
	rm -f chessy perft test_instinct_ply test_assault

FORCE:
.PHONY: all test clean FORCE
