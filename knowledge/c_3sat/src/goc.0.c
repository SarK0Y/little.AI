/* GOC.0 — goc.4 with the DoU (Domino of Units) picker.  Notes: notes/goc.0.md.
 *
 * Key difference vs goc.4: the next branching variable is not the first unhit variable of a random
 * order.  It is an unhit variable of the clause with the MAXIMUM number of hits that made their
 * literal 0 (false), among clauses that no hit has satisfied yet.  Such a clause is one step from
 * a Reduction (unit), so branching its variable the "becomes 0" way pushes the Domino of Units.
 * Everything else (random base, hits, Reduce, Verify, Dead_Branch, Luby restarts) is goc.4.
 *
 * ---- goc.4 header follows ----
 *
 *  1. Set all vars randomly (the "base" assignment).
 *  2. Take a var x (random order) and make two branches: x = 0, then x = 1.   (a "hit" on
 *     every clause that holds x)
 *  3. Reduce: a clause that has all but one variable hit, every hit making its literal
 *     false, is reduced to a unit -- the last literal is forced true (also a hit).
 *  4. Verify:  a clause with ALL its variables hit that is still false  -> Dead_Branch;
 *              every clause true under (base + hits)                    -> SAT;
 *              otherwise                                                -> Grow_Branch_Further.
 *  5. Grow: goto 2.
 *  6. All branches Dead_Branch -> UNSAT; work budget spent -> Timeout (best assignment).
 *
 * Restarts: search cost is heavy-tailed in the random base/order, so the DFS restarts from a
 * fresh random base with Luby-scheduled slices (unit G0_SLICE0 clause visits).  Slices grow
 * without bound, so any finite tree is eventually exhausted: the UNSAT proof stays complete.
 *
 * Why Dead_Branch is sound: a model satisfies every clause, so a branch that fixes all of a
 * clause's variables and leaves it false cannot agree with any model.  Verify is checked
 * incrementally (counters per clause), each fix/undo costs O(occurrences of the variable).
 *
 * Return of solver_init_goc0: -1 out of memory, 0 UNSAT proven (every branch dead),
 * 1 assignment set (a model, or on timeout the fewest-rogue assignment seen).
 */
#include "sat.h"

#include <stdlib.h>
#include <string.h>

#ifndef G0_LITFALSE
#define G0_LITFALSE 1           /* 1: first branch makes the picked literal 0 (false); 0: first branch x = 0 as in goc.4 */
#endif
#define G0_LV 8                 /* hit levels tracked (nfalse capped at G0_LV-1) */
#ifndef G0_SLICE0
#define G0_SLICE0 10000         /* Luby unit: visits of the shortest run; 0 = no restarts */
#endif
#ifndef G0_GROW
#define G0_GROW 0.0             /* <= 0: Luby schedule; > 0: geometric growth (1.0 = fixed slice, incomplete) */
#endif
#ifndef G0_BUDGET
#define G0_BUDGET 50000000ULL   /* clause visits before Timeout (~1-2 s) */
#endif

typedef enum { G0_SAT, G0_UNSAT, G0_TIMEOUT, G0_NOMEM } G0Result;
typedef struct { uint64_t decisions, conflicts, work, restarts; size_t best_rogue; } G0Stats;

typedef struct { uint32_t var; size_t perm_idx; size_t mark; int tried; int first; } G0Frame;

typedef struct {
    size_t nv, nc;
    size_t *coff; uint32_t *cv; uint8_t *cp;     /* normalised clauses: vars + sign (1 = positive) */
    size_t *ooff; uint32_t *oc; uint8_t *os;     /* occurrences per variable: clause + sign */
    uint8_t *base; int8_t *fixed;                /* random base; -1 unhit, else the hit value */
    uint32_t *nhit, *nfalse, *ntrue;             /* per clause: hit vars, hit vars with false literal,
                                                    true literals under (base + hits) */
    size_t nrogue;                               /* clauses with ntrue == 0 */
    uint32_t *rlist; int64_t *rpos;              /* the rogue clauses as a set: list + position (-1 = not in) */
    uint32_t *trail; size_t tn, qhead;
    uint64_t work;
    /* DoU index: candidate clause = no hit made it true and an unhit var is left; level = #false hits.
       lvl[c] = level or -1; lst[l*nc + i] = clause list of level l; lcnt[l]; lpos[c] = index in its list. */
    int8_t *lvl; uint32_t *lst, *lpos; size_t lcnt[G0_LV];
} G0;

static void g0_free(G0 *g) {
    free(g->coff); free(g->cv); free(g->cp); free(g->ooff); free(g->oc); free(g->os);
    free(g->rlist); free(g->rpos); free(g->base); free(g->fixed); free(g->nhit); free(g->nfalse); free(g->ntrue); free(g->trail);
    free(g->lvl); free(g->lst); free(g->lpos);
}

static int g0_lit_cmp(const void *a, const void *b) {
    const Lit *x = a, *y = b;
    if (x->var != y->var) return x->var < y->var ? -1 : 1;
    return (int)x->positive - (int)y->positive;
}

/* Level list primitives: file clause c at level nl (>= 0), or take it out (-1). */
static inline void g0_lv_set(G0 *g, uint32_t c, int nl) {
    int ol = g->lvl[c];
    if (nl == ol) return;
    if (ol >= 0) {
        uint32_t last = g->lst[(size_t)ol * g->nc + --g->lcnt[ol]], at = g->lpos[c];
        g->lst[(size_t)ol * g->nc + at] = last; g->lpos[last] = at;
    }
    if (nl >= 0) { g->lpos[c] = (uint32_t)g->lcnt[nl]; g->lst[(size_t)nl * g->nc + g->lcnt[nl]++] = c; }
    g->lvl[c] = (int8_t)nl;
}
/* level 0 (no false hit yet) is not indexed: it is the random fallback of g0_pick */
static inline int g0_cap(uint32_t nfalse) { return nfalse == 0 ? -1 : nfalse < G0_LV - 1 ? (int)nfalse : G0_LV - 1; }

/* Hit on c just counted (nhit/nfalse already updated).  Candidate = all hits false and an unhit var
 * left; a non-candidate can never become one by a hit, so only candidates are touched. */
static inline void g0_rekey_hit(G0 *g, uint32_t c, int made_false) {
    if (g->lvl[c] < 0) {                       /* level 0 -> 1 on the first false hit */
        if (made_false && g->nhit[c] == g->nfalse[c] && g->nfalse[c] == 1 && g->nhit[c] < g->coff[c + 1] - g->coff[c]) g0_lv_set(g, c, 1);
        return;
    }
    if (!made_false || g->nhit[c] == g->coff[c + 1] - g->coff[c]) g0_lv_set(g, c, -1);
    else g0_lv_set(g, c, g0_cap(g->nfalse[c]));
}
/* A hit on c just undone (counters already decremented): a candidate loses one false hit; a
 * non-candidate becomes one again iff every remaining hit is false. */
static inline void g0_rekey_unhit(G0 *g, uint32_t c) {
    if (g->lvl[c] >= 0) g0_lv_set(g, c, g0_cap(g->nfalse[c]));
    else if (g->nhit[c] == g->nfalse[c]) g0_lv_set(g, c, g0_cap(g->nfalse[c]));
}

/* Step 1 again: fresh random base assignment, no hits.  Used for the first run and every restart. */
static void g0_reset(G0 *g, Rng *rng) {
    for (size_t v = 0; v < g->nv; v++) { g->base[v] = rng_bool(rng) ? 1 : 0; g->fixed[v] = -1; }
    memset(g->nhit, 0, g->nc * sizeof *g->nhit);
    memset(g->nfalse, 0, g->nc * sizeof *g->nfalse);
    g->nrogue = 0;
    for (int l = 0; l < G0_LV; l++) g->lcnt[l] = 0;
    for (size_t c = 0; c < g->nc; c++) g->lvl[c] = -1;   /* no hits yet: nothing indexed */
    for (size_t c = 0; c < g->nc; c++) {
        uint32_t t = 0;
        for (size_t i = g->coff[c]; i < g->coff[c + 1]; i++) t += g->base[g->cv[i]] == g->cp[i];
        g->ntrue[c] = t;
        g->rpos[c] = -1;
        if (t == 0) { g->rpos[c] = (int64_t)g->nrogue; g->rlist[g->nrogue++] = (uint32_t)c; }
    }
    g->tn = g->qhead = 0; g->work = 0;
}

/* Build normalised clauses (sorted, deduplicated; tautologies dropped). false = OOM,
 * *empty = an empty clause exists (trivially UNSAT). */
static bool g0_build(G0 *g, const Cnf *cnf, Rng *rng, bool *empty) {
    size_t nv = cnf->n_vars, maxlen = 1;
    for (size_t ci = 0; ci < cnf->n_clauses; ci++) {
        size_t n = cnf_clause_len(cnf, ci);
        if (n > maxlen) maxlen = n;
    }
    Lit *tmp = malloc(maxlen * sizeof *tmp);
    g->nv = nv; g->nc = 0;
    g->coff = malloc((cnf->n_clauses + 1) * sizeof *g->coff);
    g->cv = malloc((cnf->off[cnf->n_clauses] + 1) * sizeof *g->cv);
    g->cp = malloc((cnf->off[cnf->n_clauses] + 1) * sizeof *g->cp);
    if (!tmp || !g->coff || !g->cv || !g->cp) { free(tmp); return false; }
    size_t pos = 0;
    *empty = false;
    g->coff[0] = 0;
    for (size_t ci = 0; ci < cnf->n_clauses; ci++) {
        size_t n = cnf_clause_len(cnf, ci);
        if (n == 0) { *empty = true; continue; }
        memcpy(tmp, cnf_clause(cnf, ci), n * sizeof *tmp);
        qsort(tmp, n, sizeof *tmp, g0_lit_cmp);
        size_t m = 0; bool taut = false;
        for (size_t k = 0; k < n; k++) {
            if (m && tmp[m - 1].var == tmp[k].var) {
                if (tmp[m - 1].positive != tmp[k].positive) { taut = true; break; }
                continue;                                   /* duplicate literal */
            }
            tmp[m++] = tmp[k];
        }
        if (taut) continue;
        for (size_t k = 0; k < m; k++) { g->cv[pos] = tmp[k].var; g->cp[pos] = tmp[k].positive ? 1 : 0; pos++; }
        g->coff[++g->nc] = pos;
    }
    free(tmp);

    g->ooff = calloc(nv + 1, sizeof *g->ooff);
    g->oc = malloc((pos + 1) * sizeof *g->oc);
    g->os = malloc((pos + 1) * sizeof *g->os);
    g->base = malloc(nv + 1); g->fixed = malloc(nv + 1);
    g->nhit = calloc(g->nc + 1, sizeof *g->nhit);
    g->nfalse = calloc(g->nc + 1, sizeof *g->nfalse);
    g->ntrue = calloc(g->nc + 1, sizeof *g->ntrue);
    g->trail = malloc((nv + 1) * sizeof *g->trail);
    g->rlist = malloc((g->nc + 1) * sizeof *g->rlist);
    g->rpos = malloc((g->nc + 1) * sizeof *g->rpos);
    g->lvl = malloc(g->nc + 1);
    g->lst = malloc((g->nc + 1) * G0_LV * sizeof *g->lst);
    g->lpos = malloc((g->nc + 1) * sizeof *g->lpos);
    if (!g->rlist || !g->rpos || !g->lvl || !g->lst || !g->lpos) return false;
    if (!g->ooff || !g->oc || !g->os || !g->base || !g->fixed || !g->nhit || !g->nfalse || !g->ntrue || !g->trail)
        return false;
    for (size_t i = 0; i < pos; i++) g->ooff[g->cv[i] + 1]++;
    for (size_t v = 0; v < nv; v++) g->ooff[v + 1] += g->ooff[v];
    size_t *fill = calloc(nv + 1, sizeof *fill);
    if (!fill) return false;
    for (size_t c = 0; c < g->nc; c++)
        for (size_t i = g->coff[c]; i < g->coff[c + 1]; i++) {
            size_t v = g->cv[i], at = g->ooff[v] + fill[v]++;
            g->oc[at] = (uint32_t)c; g->os[at] = g->cp[i];
        }
    free(fill);

    g0_reset(g, rng);
    return true;
}

static inline void g0_truth(G0 *g, uint32_t c, int told, int tnew) {
    if (told == tnew) return;
    if (tnew) {
        if (g->ntrue[c] == 0) {                               /* leaves the rogue set */
            int64_t at = g->rpos[c]; uint32_t last = g->rlist[--g->nrogue];
            g->rlist[at] = last; g->rpos[last] = at; g->rpos[c] = -1;
        }
        g->ntrue[c]++;
    } else {
        g->ntrue[c]--;
        if (g->ntrue[c] == 0) { g->rpos[c] = (int64_t)g->nrogue; g->rlist[g->nrogue++] = c; }   /* becomes rogue */
    }
}

/* hit v with value val */
static void g0_assign(G0 *g, uint32_t v, int val) {
    g->fixed[v] = (int8_t)val; g->trail[g->tn++] = v;
    int b = g->base[v];
    for (size_t k = g->ooff[v]; k < g->ooff[v + 1]; k++) {
        uint32_t c = g->oc[k]; int sign = g->os[k];
        g->work++;
        g->nhit[c]++;
        if (val != sign) g->nfalse[c]++;
        g0_truth(g, c, b == sign, val == sign);
        g0_rekey_hit(g, c, val != sign);
    }
}

static void g0_undo_last(G0 *g) {
    uint32_t v = g->trail[--g->tn];
    int val = g->fixed[v], b = g->base[v];
    for (size_t k = g->ooff[v]; k < g->ooff[v + 1]; k++) {
        uint32_t c = g->oc[k]; int sign = g->os[k];
        g->nhit[c]--;
        if (val != sign) g->nfalse[c]--;
        g0_truth(g, c, val == sign, b == sign);
        g0_rekey_unhit(g, c);
    }
    g->fixed[v] = -1;
}

/* Reduce (unit forcing) + Dead_Branch check over every newly hit variable. false = Dead_Branch. */
static bool g0_propagate(G0 *g) {
    while (g->qhead < g->tn) {
        uint32_t v = g->trail[g->qhead++];
        for (size_t k = g->ooff[v]; k < g->ooff[v + 1]; k++) {
            uint32_t c = g->oc[k];
            size_t len = g->coff[c + 1] - g->coff[c];
            g->work++;
            if (g->nhit[c] == len) { if (g->ntrue[c] == 0) return false; continue; }  /* all hit, still rogue */
            if (g->nhit[c] == len - 1 && g->nfalse[c] == len - 1) {                    /* reducible */
                for (size_t j = g->coff[c]; j < g->coff[c + 1]; j++)
                    if (g->fixed[g->cv[j]] < 0) { g0_assign(g, g->cv[j], g->cp[j]); break; }
            }
        }
    }
    return true;
}

/* DoU pick: clause of the highest level (most hits that made their literal 0) with an unhit
 * variable left; random clause within the level, random unhit variable within the clause.
 * *first = value of the first branch.  false = no clause has a false hit (caller falls back to the
 * random variable order). */
static bool g0_pick(G0 *g, Rng *rng, uint32_t *x, int *first) {
    for (int l = G0_LV - 1; l >= 1; l--) {
        if (!g->lcnt[l]) continue;
        uint32_t c = g->lst[(size_t)l * g->nc + rng_index(rng, g->lcnt[l])];
        size_t cnt = 0; int sign = 0; *x = UINT32_MAX;
        for (size_t j = g->coff[c]; j < g->coff[c + 1]; j++)
            if (g->fixed[g->cv[j]] < 0 && rng_index(rng, ++cnt) == 0) { *x = g->cv[j]; sign = g->cp[j]; }
        if (*x == UINT32_MAX) continue;                                   /* defensive: cannot happen */
#if G0_LITFALSE
        *first = !sign;                                                   /* literal becomes 0 */
#else
        *first = 0;
#endif
        return true;
    }
    return false;
}

static void g0_snapshot(const G0 *g, bool *out) {
    for (size_t v = 0; v < g->nv; v++) out[v] = g->fixed[v] >= 0 ? g->fixed[v] == 1 : g->base[v] == 1;
}

/* One DFS run from a fresh random base (step 1) with a random variable order, until SAT,
 * all branches dead (UNSAT), or `limit` clause visits (Timeout). */
static G0Result g0_run(G0 *g, Rng *rng, uint64_t limit, uint32_t *perm, G0Frame *fr, bool *best, G0Stats *st) {
    g0_reset(g, rng);
    size_t nv = g->nv;
    for (size_t i = 0; i < nv; i++) perm[i] = (uint32_t)i;
    for (size_t i = nv; i > 1; i--) { size_t j = rng_index(rng, i); uint32_t t = perm[i - 1]; perm[i - 1] = perm[j]; perm[j] = t; }
    G0Result res = G0_TIMEOUT;
    size_t nfr = 0;
    bool conflict = false;

    /* unit clauses are reducible with zero hits */
    for (size_t c = 0; c < g->nc && !conflict; c++) {
        if (g->coff[c + 1] - g->coff[c] != 1) continue;
        uint32_t v = g->cv[g->coff[c]]; int want = g->cp[g->coff[c]];
        if (g->fixed[v] >= 0) { if (g->fixed[v] != want) conflict = true; }
        else g0_assign(g, v, want);
    }
    if (conflict) { res = G0_UNSAT; goto done; }

    for (;;) {
        if (!conflict && g0_propagate(g)) {
            if (g->nrogue < st->best_rogue) { st->best_rogue = g->nrogue; g0_snapshot(g, best); }
            if (g->nrogue == 0) { res = G0_SAT; break; }                  /* Verify: all clauses SAT */
            if (g->work > limit) { res = G0_TIMEOUT; break; }
            size_t i = nfr ? fr[nfr - 1].perm_idx + 1 : 0;                /* Grow_Branch_Further */
            uint32_t x; int first = 0;
            if (!g0_pick(g, rng, &x, &first)) {                           /* fallback: first unhit var of the order */
                i = 0;
                while (i < nv && g->fixed[perm[i]] >= 0) i++;
                if (i >= nv) { conflict = true; continue; }               /* defensive: cannot happen */
                x = perm[i];
            }
            fr[nfr].var = x; fr[nfr].perm_idx = i; fr[nfr].mark = g->tn; fr[nfr].tried = 1; fr[nfr].first = first; nfr++;
            st->decisions++;
            g0_assign(g, x, first);                                      /* first branch */
            conflict = false;
            continue;
        }
        st->conflicts++;                                                  /* Dead_Branch: backtrack */
        for (;;) {
            if (nfr == 0) { res = G0_UNSAT; goto done; }                  /* all branches dead */
            G0Frame *f = &fr[nfr - 1];
            while (g->tn > f->mark) g0_undo_last(g);
            g->qhead = f->mark;
            if (f->tried == 1) { f->tried = 2; g0_assign(g, f->var, !f->first); conflict = false; break; }   /* second branch */
            nfr--;
        }
    }
done:
    return res;
}

/* Luby sequence 1,1,2,1,1,2,4,1,1,2,1,1,2,4,8,... (i >= 1): frequent short restarts, unbounded growth. */
static uint64_t g0_luby(uint64_t i) {
    for (;;) {
        uint64_t k = 1;
        while (((uint64_t)1 << k) - 1 < i) k++;
        if (i == ((uint64_t)1 << k) - 1) return (uint64_t)1 << (k - 1);
        i = i - ((uint64_t)1 << (k - 1)) + 1;
    }
}

/* Restart loop: slice0 = visits of the first run (0 = a single run with the whole budget);
 * each restart multiplies the slice by `grow` (grow <= 0: slice0 * Luby(restart)), so the
 * slices eventually exceed any finite tree and the UNSAT proof stays complete (grow == 1 does
 * NOT: a fixed slice cannot refute a tree larger than itself).  The best (fewest-rogue) assignment is kept. */
static G0Result g0_search(const Cnf *cnf, Rng *rng, uint64_t budget, uint64_t slice0, double grow,
                          bool *best, G0Stats *st) {
    G0 g; memset(&g, 0, sizeof g);
    memset(st, 0, sizeof *st);
    st->best_rogue = SIZE_MAX;
    bool empty = false;
    if (!g0_build(&g, cnf, rng, &empty)) { g0_free(&g); return G0_NOMEM; }
    if (empty) { g0_free(&g); return G0_UNSAT; }
    size_t nv = g.nv;
    uint32_t *perm = malloc((nv + 1) * sizeof *perm);
    G0Frame *fr = malloc((nv + 1) * sizeof *fr);
    if (!perm || !fr) { free(perm); free(fr); g0_free(&g); return G0_NOMEM; }

    G0Result res = G0_TIMEOUT;
    uint64_t spent = 0, slice = slice0 ? slice0 : budget;
    for (;;) {
        uint64_t left = budget > spent ? budget - spent : 0;
        res = g0_run(&g, rng, slice < left ? slice : left, perm, fr, best, st);
        spent += g.work;
        if (res == G0_SAT || res == G0_UNSAT || spent >= budget) break;
        st->restarts++;
        if (grow <= 0) slice = slice0 * g0_luby(st->restarts + 1);
        else { slice = (uint64_t)((double)slice * grow); if (slice < 1) slice = 1; }
    }
    st->work = spent;
    free(perm); free(fr); g0_free(&g);
    return res;
}

int solver_init_goc0(Solver *s, const SolverConfig *cfg) {
    const Cnf *cnf = solver_cnf(s);
    size_t nv = cnf->n_vars;
    if (nv == 0) { solver_set_assignment(s, NULL); return 1; }
    Rng rng = rng_new(cfg ? cfg->seed : 0);
    bool *best = calloc(nv, sizeof *best);
    if (!best) return -1;
    G0Stats st;
    G0Result r = g0_search(cnf, &rng, G0_BUDGET, G0_SLICE0, G0_GROW, best, &st);
    if (r == G0_NOMEM) { free(best); return -1; }
    if (r == G0_UNSAT) { free(best); return 0; }
    solver_set_assignment(s, best);          /* SAT: the model; Timeout: fewest rogues seen */
    free(best);
    return 1;
}
