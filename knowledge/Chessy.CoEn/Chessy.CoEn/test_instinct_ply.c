/* Focused unit tests for parameterized ply predicates in Kaa instincts. */
#define main chessy_engine_main
#include "chessy.c"
#undef main
#include <assert.h>

static InstinctRule parse_rule(const char *src) {
    char buf[256];
    InstinctRule rule;
    memset(&rule, 0, sizeof rule);
    snprintf(buf, sizeof buf, "%s", src);
    assert(parse_instinct_expr(buf, &rule));
    return rule;
}

static int matches(const char *expr, int ply) {
    int obs[N_INPUT] = {0};
    instinct_rules[I_IC] = parse_rule(expr);
    instincts_loaded = 1;
    return instinct_matches(I_IC, obs, ply);
}

static Move find_move(const Pos *p, int from, int to) {
    Move moves[256];
    int n = gen_legal(p, moves);
    for (int i = 0; i < n; i++)
        if (MFROM(moves[i]) == from && MTO(moves[i]) == to) return moves[i];
    return 0;
}

int main(void) {
    for (int i = 0; i < N_ATOMS; i++) atom_enabled[i] = 1;

    /* Queen atoms are candidate-move observations, separated by mover color. */
    {
        Pos p;
        Move moves[256], queen_move = 0;
        Eval ev = {0};
        int n;
        ap_cur = fatal_cur = 0;
        assert(pos_from_fen(&p, "4k3/8/8/8/8/8/4Q3/4K3 w - - 0 1"));
        n = gen_legal(&p, moves);
        for (int i = 0; i < n; i++)
            if (PTYPE(p.sq[MFROM(moves[i])]) == QUEEN) { queen_move = moves[i]; break; }
        assert(queen_move);
        detect(&p, queen_move, NULL, 0, -1, &ev);
        assert(ev.obs[A_QUEEN_W] && !ev.obs[A_QUEEN_B]);

        memset(&ev, 0, sizeof ev);
        queen_move = 0;
        assert(pos_from_fen(&p, "4k3/4q3/8/8/8/8/8/4K3 b - - 0 1"));
        n = gen_legal(&p, moves);
        for (int i = 0; i < n; i++)
            if (PTYPE(p.sq[MFROM(moves[i])]) == QUEEN) { queen_move = moves[i]; break; }
        assert(queen_move);
        detect(&p, queen_move, NULL, 0, -1, &ev);
        assert(ev.obs[A_QUEEN_B] && !ev.obs[A_QUEEN_W]);

        memset(&ev, 0, sizeof ev);
        /* A non-queen move must leave both observations silent. */
        assert(pos_from_fen(&p, START_FEN));
        n = gen_legal(&p, moves);
        assert(n > 0);
        detect(&p, moves[0], NULL, 0, -1, &ev);
        assert(!ev.obs[A_QUEEN_W] && !ev.obs[A_QUEEN_B]);
    }

    /* fast_karma: next-move pawn pressure on any friendly non-pawn, or
     * bishop/knight pressure on our queen. */
    {
        Pos p; Move m; Eval ev;
        /* Black b2 pawn attacks the white rook on a1 after K e1-f1. */
        assert(pos_from_fen(&p, "4k3/8/8/8/8/8/1p6/R3K3 w - - 0 1"));
        m = find_move(&p, 4, 5); assert(m);
        memset(&ev, 0, sizeof ev);
        detect(&p, m, NULL, 0, -1, &ev);
        assert(ev.obs[A_FAST_KARMA]);

        /* A clear bishop diagonal to our queen triggers fast_karma. */
        assert(pos_from_fen(&p, "7k/6b1/8/8/3Q4/8/8/K7 w - - 0 1"));
        m = find_move(&p, 0, 1); assert(m);
        memset(&ev, 0, sizeof ev);
        detect(&p, m, NULL, 0, -1, &ev);
        assert(ev.obs[A_FAST_KARMA]);

        /* A knight attack on our queen also triggers it. */
        assert(pos_from_fen(&p, "7k/8/4n3/8/3Q4/8/8/K7 w - - 0 1"));
        m = find_move(&p, 0, 1); assert(m);
        memset(&ev, 0, sizeof ev);
        detect(&p, m, NULL, 0, -1, &ev);
        assert(ev.obs[A_FAST_KARMA]);

        /* A blocked bishop ray and no pawn attack leave it silent. */
        assert(pos_from_fen(&p, "7k/6b1/5p2/8/3Q4/8/8/K7 w - - 0 1"));
        m = find_move(&p, 0, 1); assert(m);
        memset(&ev, 0, sizeof ev);
        detect(&p, m, NULL, 0, -1, &ev);
        assert(!ev.obs[A_FAST_KARMA]);

        atom_enabled[A_FAST_KARMA] = 0;
        assert(pos_from_fen(&p, "4k3/8/8/8/8/8/1p6/R3K3 w - - 0 1"));
        m = find_move(&p, 4, 5); assert(m);
        memset(&ev, 0, sizeof ev);
        detect(&p, m, NULL, 0, -1, &ev);
        assert(!ev.obs[A_FAST_KARMA]);
        atom_enabled[A_FAST_KARMA] = 1;
    }

    /* Every registered input observation must be editable in every instinct.
     * Output atoms are intentionally excluded from the input registry. */
    for (int i = 0; i < N_INPUT; i++) {
        char expr[128];
        InstinctRule r;
        snprintf(expr, sizeof expr, "%s", NAMES[i]);
        assert(parse_instinct_expr(expr, &r));
        snprintf(expr, sizeof expr, "!%s", NAMES[i]);
        assert(parse_instinct_expr(expr, &r));
    }
    {
        char mixed[] = "ATTACK /\\ good_potential /\\ !No_moves_left /\\ ply_more<3>";
        InstinctRule r;
        assert(parse_instinct_expr(mixed, &r));
        char output_atom[] = "STRONG";
        assert(!parse_instinct_expr(output_atom, &r));
        char grouped[] = "move_king /\\ (ply_more<5> \\/ _castle \\/ check)";
        assert(parse_instinct_expr(grouped, &r));
        assert(r.count == 3);
    }
    assert(matches("ply<4>", 4));
    assert(!matches("ply<4>", 3));
    assert(!matches("ply<4>", 5));

    assert(matches("ply_more<4>", 5));
    assert(!matches("ply_more<4>", 4));
    assert(!matches("ply_more<4>", 3));

    assert(matches("ply_less<4>", 3));
    assert(!matches("ply_less<4>", 4));
    assert(!matches("ply_less<4>", 5));

    assert(matches("ply_more<2> /\\ ply_less<6> /\\ attack", 3) == 0);
    /* Boolean OR and grouping: Move_king AND (late ply OR castle OR check). */
    {
        int obs[N_INPUT] = {0};
        InstinctRule r; char expr[] = "move_king /\\ (ply_more<5> \\/ _castle \\/ check)";
        assert(parse_instinct_expr(expr, &r)); instinct_rules[I_IC]=r; instincts_loaded=1;
        obs[A_MOVE_KING]=1;
        assert(!instinct_matches(I_IC, obs, 4));
        assert(instinct_matches(I_IC, obs, 6));
        obs[A_CHECK]=1; assert(instinct_matches(I_IC, obs, 1));
        obs[A_CHECK]=0; obs[A_ALT_CASTLE]=1; assert(instinct_matches(I_IC, obs, 1));
        obs[A_MOVE_KING]=0; assert(!instinct_matches(I_IC, obs, 10));
    }
    /* The combined condition also requires the ordinary input atom. */
    {
        int obs[N_INPUT] = {0};
        instinct_rules[I_IC] = parse_rule("ply_more<2> /\\ ply_less<6> /\\ attack");
        obs[A_ATTACK] = 1;
        assert(instinct_matches(I_IC, obs, 3));
        assert(!instinct_matches(I_IC, obs, 2));
        assert(!instinct_matches(I_IC, obs, 6));
    }

    /* Startup now loads both the five legacy priority slots and one
     * independently editable rule for every registered input atom. */
    assert(instincts_load());
    {
        int obs[N_INPUT] = {0};
        obs[A_QUEEN_W] = 1;
        assert(!atom_instinct_matches(A_QUEEN_W, obs, 0));
        obs[A_QUEEN_W] = 0; obs[A_QUEEN_B] = 1;
        assert(!atom_instinct_matches(A_QUEEN_B, obs, 0));
    }
    for (int i = 0; i < N_INPUT; i++) {
        int obs[N_INPUT] = {0};
        obs[i] = 1;
        if (i == A_QUEEN_W || i == A_QUEEN_B) {
            assert(!atom_instinct_matches(i, obs, 0)); /* intentionally dormant */
        } else {
            assert(atom_instinct_matches(i, obs, 0));
            obs[i] = 0;
            assert(!atom_instinct_matches(i, obs, 0));
        }
    }
    assert(instinct_rank(&(Eval){.obs = { [A_ATTACK] = 1 }}, 0) ==
           R_ATOM_BASE + (N_INPUT - 1 - A_ATTACK));
    /* The old IC slot remains above the new atom-specific layer. */
    {
        Eval ev = {0};
        ev.obs[A_IC] = 1;
        ev.obs[A_ATTACK] = 1;
        assert(instinct_rank(&ev, 0) == R_IC);
        ev.obs[A_IC] = 0;
        assert(instinct_rank(&ev, 0) ==
               R_ATOM_BASE + (N_INPUT - 1 - A_ATTACK));
    }

    {
        char bad1[] = "ply<2> /\\ ply<3>";
        char bad2[] = "ply_more<5> /\\ ply_less<6>";
        char bad3[] = "ply<-1>";
        char bad4[] = "ply<2147483648>";
        char good1[] = "ply_more<5> /\\ ply_less<7>";
        InstinctRule r;
        assert(!parse_instinct_expr(bad1, &r));
        assert(!parse_instinct_expr(bad2, &r));
        assert(!parse_instinct_expr(bad3, &r));
        assert(!parse_instinct_expr(bad4, &r));
        assert(parse_instinct_expr(good1, &r));
        instinct_rules[I_IC] = r;
        instincts_loaded = 1;
        assert(instinct_matches(I_IC, (int[N_INPUT]){0}, 6));
        assert(!instinct_matches(I_IC, (int[N_INPUT]){0}, 5));
        assert(!instinct_matches(I_IC, (int[N_INPUT]){0}, 7));
    }

    /* AL heavy-piece urgency covers all four heavy classes (Q/R/B/N) at the
     * earliest ply; a pawn-only fair exchange never becomes urgent. */
    {
        Pos p; ALResult r;
        /* knight-for-knight fair exchange taken on the candidate move */
        assert(pos_from_fen(&p, "4k3/5p2/4n3/8/3N4/8/8/4K3 w - - 0 1"));
        r = al_exchange(&p, find_move(&p, 27, 44), WHITE);          /* Nd4xe6 */
        assert(r.found && r.loss == 0 && r.heavy_ply == 0);
        /* bishop-for-knight interchange is fair but keeps its 10 material
         * cost (330 vs 320); the urgency applies, the loss penalty remains */
        assert(pos_from_fen(&p, "4k3/5p2/4n3/8/2B5/8/8/4K3 w - - 0 1"));
        r = al_exchange(&p, find_move(&p, 26, 44), WHITE);          /* Bc4xe6 */
        assert(r.found && r.loss == 10 && r.heavy_ply == 0);
        /* rook-for-rook keeps its urgent ply 0 */
        assert(pos_from_fen(&p, "4k3/5p2/4r3/8/8/8/8/4R1K1 w - - 0 1"));
        r = al_exchange(&p, find_move(&p, 4, 44), WHITE);           /* Re1xe6 */
        assert(r.found && r.heavy_ply == 0);
        /* a fair pawn exchange captures no heavy piece */
        assert(pos_from_fen(&p, "4k3/3p4/8/4p3/3P4/8/8/4K3 w - - 0 1"));
        r = al_exchange(&p, find_move(&p, 27, 36), WHITE);           /* d4xe5 */
        assert(r.found && r.loss == 0 && r.heavy_ply == INT_MAX);
    }

    /* Pawn blockade: landing on the push square of an enemy pawn that was
     * still free to advance. */
    {
        Pos p; Move m; Eval ev;
        /* White Nf2-e4 stops the black e5 pawn; Nf2-h3 does not */
        assert(pos_from_fen(&p, "4k3/8/8/4p3/8/8/5N2/4K3 w - - 0 1"));
        m = find_move(&p, 13, 28); assert(m);
        memset(&ev, 0, sizeof ev);
        detect(&p, m, NULL, 0, -1, &ev);
        assert(ev.obs[A_BLOCKADE]);
        m = find_move(&p, 13, 23); assert(m);                        /* Nf2-h3 */
        memset(&ev, 0, sizeof ev);
        detect(&p, m, NULL, 0, -1, &ev);
        assert(!ev.obs[A_BLOCKADE]);
        /* Black Ng6-e5 stops the white e4 pawn */
        assert(pos_from_fen(&p, "4k3/8/6n1/8/4P3/8/8/4K3 b - - 0 1"));
        m = find_move(&p, 46, 36); assert(m);
        memset(&ev, 0, sizeof ev);
        detect(&p, m, NULL, 0, -1, &ev);
        assert(ev.obs[A_BLOCKADE]);
        /* the L1 mask switches the detector off */
        atom_enabled[A_BLOCKADE] = 0;
        assert(pos_from_fen(&p, "4k3/8/8/4p3/8/8/5N2/4K3 w - - 0 1"));
        m = find_move(&p, 13, 28); assert(m);
        memset(&ev, 0, sizeof ev);
        detect(&p, m, NULL, 0, -1, &ev);
        assert(!ev.obs[A_BLOCKADE]);
        atom_enabled[A_BLOCKADE] = 1;
    }

    /* Friendly-piece clearance: pawn moves that open lines for our sliders. */
    {
        Pos p; Move m; Eval ev;
        /* 1.e4 opens lines for the queen and the f1 bishop */
        assert(pos_from_fen(&p, START_FEN));
        m = find_move(&p, 12, 28); assert(m);                        /* e2-e4 */
        memset(&ev, 0, sizeof ev);
        detect(&p, m, NULL, 0, -1, &ev);
        assert(ev.obs[A_CLEARANCE] && ev.clr_delta > 0);
        /* a pawn with no slider behind it opens nothing */
        assert(pos_from_fen(&p, "4k3/8/8/8/8/8/4P3/4K3 w - - 0 1"));
        m = find_move(&p, 12, 28); assert(m);                        /* e2-e4 */
        memset(&ev, 0, sizeof ev);
        detect(&p, m, NULL, 0, -1, &ev);
        assert(!ev.obs[A_CLEARANCE] && ev.clr_delta == 0);
        /* a knight move in front of a rook is not a clearance move */
        assert(pos_from_fen(&p, "4k3/8/8/8/8/8/3N4/3R4 w - - 0 1"));
        m = find_move(&p, 11, 21); assert(m);                        /* Nd2-f3 */
        memset(&ev, 0, sizeof ev);
        detect(&p, m, NULL, 0, -1, &ev);
        assert(!ev.obs[A_CLEARANCE] && ev.clr_delta == 0);
        /* the L1 mask switches the detector off */
        atom_enabled[A_CLEARANCE] = 0;
        assert(pos_from_fen(&p, START_FEN));
        m = find_move(&p, 12, 28); assert(m);
        memset(&ev, 0, sizeof ev);
        detect(&p, m, NULL, 0, -1, &ev);
        assert(!ev.obs[A_CLEARANCE]);
        atom_enabled[A_CLEARANCE] = 1;
    }

    /* Mutual support: directed protection relations between friendly pieces,
     * compared across one move by piece identity. */
    {
        Pos p, after; Move m; Eval ev; SupportResult sp;
        /* Ra1-f1 keeps the rook->king relation and adds king->rook: dS=+1 */
        assert(pos_from_fen(&p, "4k3/8/8/8/8/8/8/R5KR w - - 0 1"));
        m = find_move(&p, 0, 5); assert(m);                        /* Ra1-f1 */
        after = make_move(&p, m);
        mutual_support(&p, &after, WHITE, m, &sp);
        assert(sp.before == 3 && sp.after == 4);
        assert(sp.delta == 1 && sp.broken == 0 && sp.fresh == 1);
        memset(&ev, 0, sizeof ev);
        detect(&p, m, NULL, 0, -1, &ev);
        assert(ev.obs[A_MUTUAL] && ev.ms_delta == 1 && ev.ms_broken == 0);
        /* Rh1-h5 abandons the mutual rook/king pair: 2 relations break */
        m = find_move(&p, 7, 47); assert(m);                       /* Rh1-h5 */
        memset(&ev, 0, sizeof ev);
        detect(&p, m, NULL, 0, -1, &ev);
        assert(!ev.obs[A_MUTUAL] && ev.ms_delta == -2 && ev.ms_broken == 2);
        /* castling keeps rook->king and adds king->rook */
        assert(pos_from_fen(&p, "4k3/8/8/8/8/8/8/4K2R w K - 0 1"));
        m = find_move(&p, 4, 6); assert(m);                        /* O-O */
        memset(&ev, 0, sizeof ev);
        detect(&p, m, NULL, 0, -1, &ev);
        assert(ev.obs[A_CASTLE] && ev.obs[A_MUTUAL] &&
               ev.ms_delta == 1 && ev.ms_broken == 0);
        /* the mover can also interpose on a defending ray: Nd2-f1 breaks
         * rook a1 -> king g1 while the knight gains two protectors */
        assert(pos_from_fen(&p, "7k/8/8/8/8/8/3N4/R5K1 w - - 0 1"));
        m = find_move(&p, 11, 5); assert(m);                      /* Nd2-f1 */
        memset(&ev, 0, sizeof ev);
        detect(&p, m, NULL, 0, -1, &ev);
        assert(ev.ms_delta == 1 && ev.ms_broken == 1 && ev.ms_fresh == 2);
        /* a pawn leaving its defended knight also abandons its own king
         * defender: d2-d3 breaks pawn->N and king->pawn */
        assert(pos_from_fen(&p, "4k3/8/8/8/8/2N5/3P4/4K3 w - - 0 1"));
        m = find_move(&p, 11, 19); assert(m);                     /* d2-d3 */
        memset(&ev, 0, sizeof ev);
        detect(&p, m, NULL, 0, -1, &ev);
        assert(!ev.obs[A_MUTUAL] && ev.ms_delta == -2 && ev.ms_broken == 2);
        /* the L1 mask switches the detector off */
        atom_enabled[A_MUTUAL] = 0;
        assert(pos_from_fen(&p, "4k3/8/8/8/8/8/8/R5KR w - - 0 1"));
        m = find_move(&p, 0, 5); assert(m);                       /* Ra1-f1 */
        memset(&ev, 0, sizeof ev);
        detect(&p, m, NULL, 0, -1, &ev);
        assert(!ev.obs[A_MUTUAL] && ev.ms_delta == 0);
        atom_enabled[A_MUTUAL] = 1;
    }

    /* Action map kill_list: enemy heavies are ordered by distance to OUR
     * king (closer = shorter list = higher rank); ties prefer the more
     * valuable piece, then the lower square. Only the four closest are
     * listed; pawns never enter the list. */
    {
        Pos p;
        int rank[64];
        /* queen b2 (dist 1) outranks the two dist-3 rooks; the lower square
         * (h1) wins the tie and takes rank 2 */
        assert(pos_from_fen(&p, "4k3/8/8/8/4r3/8/1q6/4K2r w - - 0 1"));
        kill_list_rank(&p, WHITE, rank);
        assert(rank[9] == 1 && rank[7] == 2 && rank[28] == 3);
        /* the fifth enemy heavy stays off the short list: queen, both rooks
         * and the b7 knight (lower square at dist 6) fill ranks 1-4 */
        assert(pos_from_fen(&p, "4k3/1n4n1/8/8/4r3/8/1q6/4K2r w - - 0 1"));
        kill_list_rank(&p, WHITE, rank);
        assert(rank[9] == 1 && rank[7] == 2 && rank[28] == 3 && rank[49] == 4 && rank[54] == 0);
        /* equal distance and value: the lower square is listed first */
        assert(pos_from_fen(&p, "4k3/8/8/8/8/4r3/2r5/4K3 w - - 0 1"));
        kill_list_rank(&p, WHITE, rank);
        assert(rank[10] == 1 && rank[20] == 2);            /* c2 and e3, both dist 2 */
        /* equal distance: the more valuable piece is listed first */
        assert(pos_from_fen(&p, "4k3/8/8/8/8/4r3/2q5/4K3 w - - 0 1"));
        kill_list_rank(&p, WHITE, rank);
        assert(rank[10] == 1 && rank[20] == 2);            /* queen c2 before rook e3 */
    }

    /* Action map scoring: pawn vs pawn block, pawn vs heavy urgency,
     * knight prefer-to-kill, graded by the kill_list rank. */
    {
        Pos p, after; Move m; int kr[64];
        /* 1. pawn vs pawn: the pawn push onto the enemy pawn's push square */
        assert(pos_from_fen(&p, "4k3/8/8/3p4/8/3P4/8/4K3 w - - 0 1"));
        m = find_move(&p, 19, 27); assert(m);                        /* d3-d4 */
        after = make_move(&p, m);
        kill_list_rank(&p, WHITE, kr);                               /* no heavies: all ranks 0 */
        assert(action_map_score(&p, &after, m, kr, 1) == 30000);
        /* the same move is worth nothing without the pawn-block observation */
        assert(action_map_score(&p, &after, m, kr, 0) == 0);
        /* 2. pawn vs heavy: killing the queen is the asap move */
        assert(pos_from_fen(&p, "4k3/8/8/2q5/3P4/8/8/4K3 w - - 0 1"));
        m = find_move(&p, 27, 34); assert(m);                        /* d4xc5 */
        after = make_move(&p, m);
        kill_list_rank(&p, WHITE, kr);                               /* the queen: dist 4, rank 1 */
        assert(kr[34] == 1);
        assert(action_map_score(&p, &after, m, kr, 0) == (5 - 1) * 40000);
        /* 3. knight vs knight: prefer to kill, graded by rank */
        assert(pos_from_fen(&p, "4k3/8/8/3n4/4n3/2N5/8/4K3 w - - 0 1"));
        kill_list_rank(&p, WHITE, kr);                               /* e4 (dist 3) before d5 (dist 4) */
        assert(kr[28] == 1 && kr[35] == 2);
        m = find_move(&p, 18, 28); assert(m);                        /* Nc3xe4 */
        after = make_move(&p, m);
        assert(action_map_score(&p, &after, m, kr, 0) == (5 - 1) * 15000);
        m = find_move(&p, 18, 35); assert(m);                        /* Nc3xd5 */
        after = make_move(&p, m);
        assert(action_map_score(&p, &after, m, kr, 0) == (5 - 2) * 15000);
    }

    puts("Kaa instinct atom and ply tests passed");
    return 0;
}
