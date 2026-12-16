/* Focused unit tests for parameterized ply predicates in Kaa instincts. */
#define main chessy_engine_main
#include "chessy.c"
#undef main
#include <assert.h>

static InstinctRule parse_rule(const char *src) {
    char buf[256];
    InstinctRule rule;
    memset(&rule, 0, sizeof rule);
    rule.ply_eq = rule.ply_more = rule.ply_less = -1;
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

    puts("Kaa instinct atom and ply tests passed");
    return 0;
}
