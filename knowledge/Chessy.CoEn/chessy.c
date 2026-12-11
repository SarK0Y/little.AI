/* chessy.c - Chessy.CoEn: chess engine whose move choice is a CoEn context query.
 *
 * detectors (seed "reflexes", written by hand)  -> observations of base atoms (triggered / silent)
 * seed rules (3-CNF, grouped in modules)        -> define output atoms STRONG / GOOD / BAD / FORBID
 * context (phase, material balance)             -> LCM: switches modules, flips polarity of TRADE
 * per move: compile masked CNF + observations, DPLL asks which outputs are forced.
 */
#include "chess.h"
#include "coen.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { A_MATE, A_STALE, A_CHECK, A_WINS, A_LOSES, A_HANG, A_TRADE, A_DEVELOP, A_CENTER,
       A_CASTLE, A_KINGACT, A_PUSH, A_REPEAT, N_INPUT,
       O_STRONG = N_INPUT, O_GOOD, O_BAD, O_FORBID, N_ATOMS };
static const char *NAMES[N_ATOMS] = {"MATE", "STALE", "CHECK", "WINS", "LOSES", "HANG", "TRADE", "DEVELOP",
    "CENTER", "CASTLE", "KINGACT", "PUSH", "REPEAT", "STRONG", "GOOD", "BAD", "FORBID"};
enum { M_CORE, M_DRAW_AVOID, M_DRAW_SEEK, M_OPENING, M_MIDDLE, M_ENDGAME, M_TRADES };

static const int VAL[7] = {0, 100, 320, 330, 500, 900, 0};

/* ---------- seed rules ---------- */
static void seed(Co *co) {
    co_init(co);
    for (int i = 0; i < N_ATOMS; i++) co_atom(co, NAMES[i]);   /* fixed atom ids */
    co_rule(co, M_CORE,       "-MATE STRONG");
    co_rule(co, M_CORE,       "-WINS STRONG");
    co_rule(co, M_CORE,       "-LOSES BAD");
    co_rule(co, M_CORE,       "-CHECK -e:HANG GOOD");          /* check, and silence of HANG = safe */
    co_rule(co, M_DRAW_AVOID, "-STALE FORBID");
    co_rule(co, M_DRAW_AVOID, "-REPEAT BAD");
    co_rule(co, M_DRAW_SEEK,  "-STALE STRONG");                /* behind: a draw is a good result */
    co_rule(co, M_DRAW_SEEK,  "-REPEAT -e:HANG GOOD");
    co_rule(co, M_OPENING,    "-DEVELOP -e:HANG GOOD");
    co_rule(co, M_OPENING,    "-CENTER -e:HANG GOOD");
    co_rule(co, M_OPENING,    "-CASTLE -e:HANG GOOD");
    co_rule(co, M_MIDDLE,     "-CASTLE -e:HANG GOOD");
    co_rule(co, M_MIDDLE,     "-DEVELOP -e:HANG GOOD");
    co_rule(co, M_ENDGAME,    "-KINGACT -e:HANG GOOD");
    co_rule(co, M_ENDGAME,    "-PUSH -e:HANG GOOD");
    co_rule(co, M_TRADES,     "-TRADE -e:HANG GOOD");          /* L2 flips TRADE when behind */
}

/* ---------- context (LCM) ---------- */
typedef struct { int phase, bal; } Ctx;                          /* phase 0/1/2, bal -1/0/+1 */

static int material(const Pos *p, int side) {
    int m = 0;
    for (int i = 0; i < 64; i++) if (p->sq[i] && PCOL(p->sq[i]) == side) m += VAL[PTYPE(p->sq[i])];
    return m;
}
static int nonpawn(const Pos *p) {
    int m = 0;
    for (int i = 0; i < 64; i++) { int t = PTYPE(p->sq[i]); if (t >= KNIGHT && t <= QUEEN) m += VAL[t]; }
    return m;
}

static Ctx set_context(Co *co, const Pos *p) {
    Ctx c;
    int total = nonpawn(p), bal = material(p, p->side) - material(p, p->side ^ 1);
    c.phase = total <= 3000 ? 2 : (p->full <= 10 ? 0 : 1);
    c.bal = bal >= 200 ? 1 : (bal <= -200 ? -1 : 0);
    co_reset(co);
    co->module_on[M_CORE] = 1;
    co->module_on[c.phase == 0 ? M_OPENING : c.phase == 1 ? M_MIDDLE : M_ENDGAME] = 1;
    co->module_on[c.bal < 0 ? M_DRAW_SEEK : M_DRAW_AVOID] = 1;
    co->module_on[M_TRADES] = c.bal != 0;
    if (c.bal < 0) co->mask[A_TRADE].flip = 1;                   /* behind: trading reads reversed */
    return c;
}

/* ---------- detectors ---------- */
typedef struct { int gain, threat, net, pst; int obs[N_INPUT]; } Eval;

static int cheb(int sq, int tr, int tf) { int dr = abs((sq >> 3) - tr), df = abs((sq & 7) - tf); return dr > df ? dr : df; }
static int center_dist(int sq) {
    int a = cheb(sq, 3, 3), b = cheb(sq, 3, 4), c = cheb(sq, 4, 3), d = cheb(sq, 4, 4);
    int m = a; if (b < m) m = b; if (c < m) m = c; if (d < m) m = d; return m;
}

static void detect(const Pos *p, Move m, const uint64_t *hist, int nh, Eval *ev) {
    int from = MFROM(m), to = MTO(m), promo = MPROMO(m), s = p->side;
    int pc = p->sq[from], t = PTYPE(pc);
    int victim = PTYPE(p->sq[to]);
    if (t == PAWN && !p->sq[to] && (from & 7) != (to & 7)) victim = PAWN;
    int gain = VAL[victim] + (promo ? VAL[promo] - 100 : 0);

    Pos n = make_move(p, m);
    Move lm[256]; int cnt = gen_legal(&n, lm);
    int chk = in_check(&n, n.side);
    int threat = 0;
    for (int i = 0; i < cnt; i++) {
        int f2 = MFROM(lm[i]), t2 = MTO(lm[i]), pr2 = MPROMO(lm[i]);
        int mt = PTYPE(n.sq[f2]), v2 = PTYPE(n.sq[t2]);
        if (mt == PAWN && !n.sq[t2] && (f2 & 7) != (t2 & 7)) v2 = PAWN;
        int g = VAL[v2] + (pr2 ? VAL[pr2] - 100 : 0);
        if (!g) continue;
        Pos n2 = make_move(&n, lm[i]);
        if (attacked(&n2, t2, s)) g -= VAL[pr2 ? pr2 : mt];       /* we can recapture */
        if (g > threat) threat = g;
    }
    int net = gain - threat;

    uint64_t h = pos_hash(&n); int rep = 0;
    for (int i = 0; i < nh; i++) if (hist[i] == h) rep = 1;

    int cdist_from = center_dist(from), cdist_to = center_dist(to);
    int r = to >> 3, f = to & 7;
    ev->gain = gain; ev->threat = threat; ev->net = net;
    ev->obs[A_MATE]   = cnt == 0 && chk;
    ev->obs[A_STALE]  = cnt == 0 && !chk;
    ev->obs[A_CHECK]  = chk;
    ev->obs[A_WINS]   = net > 0;
    ev->obs[A_LOSES]  = net < 0;
    ev->obs[A_HANG]   = threat > 0;
    ev->obs[A_TRADE]  = gain > 0 && net == 0;
    ev->obs[A_DEVELOP]= (t == KNIGHT || t == BISHOP) && (from >> 3) == (s == WHITE ? 0 : 7);
    ev->obs[A_CENTER] = (r == 3 || r == 4) && f >= 2 && f <= 5;
    ev->obs[A_CASTLE] = t == KING && abs(to - from) == 2;
    ev->obs[A_KINGACT]= t == KING && cdist_to < cdist_from;
    ev->obs[A_PUSH]   = t == PAWN && !victim;
    ev->obs[A_REPEAT] = rep;
    int dr = r < 4 ? 3 - r : r - 4, df = f < 4 ? 3 - f : f - 4;
    ev->pst = 6 - (dr + df);
    if (t == PAWN) ev->pst = (s == WHITE ? r : 7 - r);
    if (t == KING) ev->pst = 0;
}

/* ---------- decision ---------- */
typedef struct { Move m; int tier, key; Eval ev; int f[4]; } Cand;

static int cmp_desc(const void *a, const void *b) { return ((const Cand *)b)->key - ((const Cand *)a)->key; }

static int evaluate_moves(const Pos *p, const uint64_t *hist, int nh, Co *co, Cand *cs, Ctx *ctx) {
    Move lm[256]; int n = gen_legal(p, lm);
    *ctx = set_context(co, p);
    for (int i = 0; i < n; i++) {
        Cand *c = &cs[i]; c->m = lm[i];
        detect(p, lm[i], hist, nh, &c->ev);
        for (int a = 0; a < N_INPUT; a++) co->obs[a] = c->ev.obs[a];
        CoCnf f; co_compile(co, &f);
        for (int k = 0; k < 4; k++) c->f[k] = co_forced(&f, O_STRONG + k);
        int strong = c->f[0] == 1, good = c->f[1] == 1, bad = c->f[2] == 1, forbid = c->f[3] == 1;
        c->tier = forbid ? -3 : strong ? 3 : bad ? -1 : good ? 2 : 0;
        c->key = c->tier * 1000000 + c->ev.net * 100 + c->ev.pst;
    }
    return n;
}

static Move choose(const Pos *p, const uint64_t *hist, int nh, Co *co) {
    Cand cs[256]; Ctx ctx;
    int n = evaluate_moves(p, hist, nh, co, cs, &ctx);
    if (!n) return 0;
    int best = 0;
    for (int i = 1; i < n; i++) if (cs[i].key > cs[best].key) best = i;
    return cs[best].m;
}

static void explain(const Pos *p, const uint64_t *hist, int nh, Co *co) {
    Cand cs[256]; Ctx ctx; char fen[100], ms[8];
    int n = evaluate_moves(p, hist, nh, co, cs, &ctx);
    pos_to_fen(p, fen);
    const char *ph[] = {"opening", "middlegame", "endgame"}, *bl[] = {"behind", "even", "ahead"};
    printf("%s\ncontext: %s, %s  (modules on:", fen, ph[ctx.phase], bl[ctx.bal + 1]);
    const char *mn[] = {"CORE", "DRAW_AVOID", "DRAW_SEEK", "OPENING", "MIDDLE", "ENDGAME", "TRADES"};
    for (int i = 0; i < 7; i++) if (co->module_on[i]) printf(" %s", mn[i]);
    printf(")%s\n", ctx.bal < 0 ? "  [TRADE flipped]" : "");
    qsort(cs, n, sizeof *cs, cmp_desc);
    for (int i = 0; i < n; i++) {
        move_to_str(cs[i].m, ms);
        printf("%-6s tier %2d  gain %4d threat %4d  forced:", ms, cs[i].tier, cs[i].ev.gain, cs[i].ev.threat);
        for (int k = 0; k < 4; k++) if (cs[i].f[k] == 1) printf(" %s", NAMES[O_STRONG + k]);
        printf("  atoms:");
        for (int a = 0; a < N_INPUT; a++) if (cs[i].ev.obs[a]) printf(" %s", NAMES[a]);
        printf("\n");
    }
}

/* ---------- game / UCI ---------- */
typedef struct { Pos pos; uint64_t hist[4096]; int nh; } Game;

static void game_set(Game *g, const char *fen) {
    pos_from_fen(&g->pos, fen); g->nh = 0; g->hist[g->nh++] = pos_hash(&g->pos);
}
static int game_move(Game *g, const char *s) {
    Move m = str_to_move(&g->pos, s); if (!m) return 0;
    g->pos = make_move(&g->pos, m);
    if (g->nh < 4095) g->hist[g->nh++] = pos_hash(&g->pos);
    return 1;
}

static void uci_loop(Co *co) {
    Game g; game_set(&g, START_FEN);
    char line[4096], ms[8];
    while (fgets(line, sizeof line, stdin)) {
        if (!strncmp(line, "uci\n", 4)) puts("id name Chessy.CoEn 0\nid author little.AI\nuciok");
        else if (!strncmp(line, "isready", 7)) puts("readyok");
        else if (!strncmp(line, "ucinewgame", 10)) game_set(&g, START_FEN);
        else if (!strncmp(line, "position", 8)) {
            char *mv = strstr(line, " moves");
            if (mv) *mv = 0;
            if (strstr(line, "startpos")) game_set(&g, START_FEN);
            else { char *f = strstr(line, "fen "); if (f) { f += 4; f[strcspn(f, "\n")] = 0; game_set(&g, f); } }
            if (mv) for (char *t = strtok(mv + 7, " \n"); t; t = strtok(NULL, " \n")) game_move(&g, t);
        } else if (!strncmp(line, "go", 2)) {
            Move m = choose(&g.pos, g.hist, g.nh, co);
            if (m) { move_to_str(m, ms); printf("bestmove %s\n", ms); } else puts("bestmove 0000");
        } else if (!strncmp(line, "quit", 4)) break;
        fflush(stdout);
    }
}

/* ---------- self-test: Chessy vs random mover ---------- */
static unsigned rnd_state = 12345;
static unsigned rnd(void) { rnd_state = rnd_state * 1103515245u + 12345u; return (rnd_state >> 16) & 0x7fff; }

static int play_vs_random(Co *co, int chessy_side, int verbose) {   /* +1 chessy wins, 0 draw, -1 loss */
    Game g; game_set(&g, START_FEN); char ms[8];
    for (int ply = 0; ply < 300; ply++) {
        Move l[256]; int n = gen_legal(&g.pos, l);
        if (!n) return in_check(&g.pos, g.pos.side) ? (g.pos.side == chessy_side ? -1 : 1) : 0;
        if (g.pos.half >= 100) return 0;
        Move m = g.pos.side == chessy_side ? choose(&g.pos, g.hist, g.nh, co) : l[rnd() % n];
        if (verbose) { move_to_str(m, ms); printf("%s ", ms); }
        char s[8]; move_to_str(m, s); game_move(&g, s);
    }
    return 0;
}

int main(int argc, char **argv) {
    Co co; seed(&co);
    if (argc < 2) { uci_loop(&co); return 0; }
    Game g;
    if (!strcmp(argv[1], "explain")) {
        game_set(&g, argc > 2 ? argv[2] : START_FEN); explain(&g.pos, g.hist, g.nh, &co);
    } else if (!strcmp(argv[1], "bestmove")) {
        game_set(&g, argc > 2 ? argv[2] : START_FEN);
        Move m = choose(&g.pos, g.hist, g.nh, &co); char ms[8]; move_to_str(m, ms); puts(ms);
    } else if (!strcmp(argv[1], "vsrandom")) {
        int games = argc > 2 ? atoi(argv[2]) : 10, w = 0, d = 0, l = 0;
        for (int i = 0; i < games; i++) {
            int r = play_vs_random(&co, i & 1, 0);
            if (r > 0) w++; else if (r < 0) l++; else d++;
        }
        printf("Chessy.CoEn vs random: +%d =%d -%d  (%d games)\n", w, d, l, games);
    } else { fprintf(stderr, "usage: chessy [explain [fen] | bestmove [fen] | vsrandom N]   (no args: UCI)\n"); return 1; }
    return 0;
}
