/* GOC.4 — Gold/Good Chain, branching form.  Spec: notes/goc.4.spec.md; notes: notes/goc.4.md.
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
 * fresh random base with Luby-scheduled slices (unit G4_SLICE0 clause visits).  Slices grow
 * without bound, so any finite tree is eventually exhausted: the UNSAT proof stays complete.
 *
 * Why Dead_Branch is sound: a model satisfies every clause, so a branch that fixes all of a
 * clause's variables and leaves it false cannot agree with any model.  Verify is checked
 * incrementally (counters per clause), each fix/undo costs O(occurrences of the variable).
 *
 * Return of solver_init_goc4: -1 out of memory, 0 UNSAT proven (every branch dead),
 * 1 assignment set (a model, or on timeout the fewest-rogue assignment seen).
 */
#include "sat.h"

#include <stdlib.h>
#include <string.h>

#ifndef G4_FOCUS
#define G4_FOCUS 0              /* 1: branch on a random unhit var of a random ROGUE clause (still complete) */
#endif
#ifndef G4_SLICE0
#define G4_SLICE0 10000         /* Luby unit: visits of the shortest run; 0 = no restarts */
#endif
#ifndef G4_GROW
#define G4_GROW 0.0             /* <= 0: Luby schedule; > 0: geometric growth (1.0 = fixed slice, incomplete) */
#endif
#ifndef G4_BUDGET
#define G4_BUDGET 50000000ULL   /* clause visits before Timeout (~1-2 s) */
#endif

typedef enum { G4_SAT, G4_UNSAT, G4_TIMEOUT, G4_NOMEM } G4Result;
typedef struct { uint64_t decisions, conflicts, work, restarts; size_t best_rogue; } G4Stats;

typedef struct { uint32_t var; size_t perm_idx; size_t mark; int tried; } G4Frame;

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
} G4;

static void g4_free(G4 *g) {
    free(g->coff); free(g->cv); free(g->cp); free(g->ooff); free(g->oc); free(g->os);
    free(g->rlist); free(g->rpos); free(g->base); free(g->fixed); free(g->nhit); free(g->nfalse); free(g->ntrue); free(g->trail);
}

static int g4_lit_cmp(const void *a, const void *b) {
    const Lit *x = a, *y = b;
    if (x->var != y->var) return x->var < y->var ? -1 : 1;
    return (int)x->positive - (int)y->positive;
}

/* Step 1 again: fresh random base assignment, no hits.  Used for the first run and every restart. */
static void g4_reset(G4 *g, Rng *rng) {
    for (size_t v = 0; v < g->nv; v++) { g->base[v] = rng_bool(rng) ? 1 : 0; g->fixed[v] = -1; }
    memset(g->nhit, 0, g->nc * sizeof *g->nhit);
    memset(g->nfalse, 0, g->nc * sizeof *g->nfalse);
    g->nrogue = 0;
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
static bool g4_build(G4 *g, const Cnf *cnf, Rng *rng, bool *empty) {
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
        qsort(tmp, n, sizeof *tmp, g4_lit_cmp);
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
    if (!g->rlist || !g->rpos) return false;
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

    g4_reset(g, rng);
    return true;
}

static inline void g4_truth(G4 *g, uint32_t c, int told, int tnew) {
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
static void g4_assign(G4 *g, uint32_t v, int val) {
    g->fixed[v] = (int8_t)val; g->trail[g->tn++] = v;
    int b = g->base[v];
    for (size_t k = g->ooff[v]; k < g->ooff[v + 1]; k++) {
        uint32_t c = g->oc[k]; int sign = g->os[k];
        g->work++;
        g->nhit[c]++;
        if (val != sign) g->nfalse[c]++;
        g4_truth(g, c, b == sign, val == sign);
    }
}

static void g4_undo_last(G4 *g) {
    uint32_t v = g->trail[--g->tn];
    int val = g->fixed[v], b = g->base[v];
    for (size_t k = g->ooff[v]; k < g->ooff[v + 1]; k++) {
        uint32_t c = g->oc[k]; int sign = g->os[k];
        g->nhit[c]--;
        if (val != sign) g->nfalse[c]--;
        g4_truth(g, c, val == sign, b == sign);
    }
    g->fixed[v] = -1;
}

/* Reduce (unit forcing) + Dead_Branch check over every newly hit variable. false = Dead_Branch. */
static bool g4_propagate(G4 *g) {
    while (g->qhead < g->tn) {
        uint32_t v = g->trail[g->qhead++];
        for (size_t k = g->ooff[v]; k < g->ooff[v + 1]; k++) {
            uint32_t c = g->oc[k];
            size_t len = g->coff[c + 1] - g->coff[c];
            g->work++;
            if (g->nhit[c] == len) { if (g->ntrue[c] == 0) return false; continue; }  /* all hit, still rogue */
            if (g->nhit[c] == len - 1 && g->nfalse[c] == len - 1) {                    /* reducible */
                for (size_t j = g->coff[c]; j < g->coff[c + 1]; j++)
                    if (g->fixed[g->cv[j]] < 0) { g4_assign(g, g->cv[j], g->cp[j]); break; }
            }
        }
    }
    return true;
}

static void g4_snapshot(const G4 *g, bool *out) {
    for (size_t v = 0; v < g->nv; v++) out[v] = g->fixed[v] >= 0 ? g->fixed[v] == 1 : g->base[v] == 1;
}

/* One DFS run from a fresh random base (step 1) with a random variable order, until SAT,
 * all branches dead (UNSAT), or `limit` clause visits (Timeout). */
static G4Result g4_run(G4 *g, Rng *rng, uint64_t limit, uint32_t *perm, G4Frame *fr, bool *best, G4Stats *st) {
    g4_reset(g, rng);
    size_t nv = g->nv;
    for (size_t i = 0; i < nv; i++) perm[i] = (uint32_t)i;
    for (size_t i = nv; i > 1; i--) { size_t j = rng_index(rng, i); uint32_t t = perm[i - 1]; perm[i - 1] = perm[j]; perm[j] = t; }
    G4Result res = G4_TIMEOUT;
    size_t nfr = 0;
    bool conflict = false;

    /* unit clauses are reducible with zero hits */
    for (size_t c = 0; c < g->nc && !conflict; c++) {
        if (g->coff[c + 1] - g->coff[c] != 1) continue;
        uint32_t v = g->cv[g->coff[c]]; int want = g->cp[g->coff[c]];
        if (g->fixed[v] >= 0) { if (g->fixed[v] != want) conflict = true; }
        else g4_assign(g, v, want);
    }
    if (conflict) { res = G4_UNSAT; goto done; }

    for (;;) {
        if (!conflict && g4_propagate(g)) {
            if (g->nrogue < st->best_rogue) { st->best_rogue = g->nrogue; g4_snapshot(g, best); }
            if (g->nrogue == 0) { res = G4_SAT; break; }                  /* Verify: all clauses SAT */
            if (g->work > limit) { res = G4_TIMEOUT; break; }
            size_t i = nfr ? fr[nfr - 1].perm_idx + 1 : 0;                /* Grow_Branch_Further */
            uint32_t x;
#if G4_FOCUS
            {   /* random rogue clause, random unhit variable in it */
                uint32_t c = g->rlist[rng_index(rng, g->nrogue)];
                size_t cnt = 0, len = g->coff[c + 1] - g->coff[c]; x = UINT32_MAX;
                for (size_t j = 0; j < len; j++)
                    if (g->fixed[g->cv[g->coff[c] + j]] < 0 && rng_index(rng, ++cnt) == 0) x = g->cv[g->coff[c] + j];
                if (x == UINT32_MAX) { conflict = true; continue; }       /* defensive: cannot happen */
                i = 0;
            }
#else
            while (i < nv && g->fixed[perm[i]] >= 0) i++;
            if (i >= nv) { conflict = true; continue; }                  /* defensive: cannot happen */
            x = perm[i];
#endif
            fr[nfr].var = x; fr[nfr].perm_idx = i; fr[nfr].mark = g->tn; fr[nfr].tried = 1; nfr++;
            st->decisions++;
            g4_assign(g, x, 0);                                          /* first branch x = 0 */
            conflict = false;
            continue;
        }
        st->conflicts++;                                                  /* Dead_Branch: backtrack */
        for (;;) {
            if (nfr == 0) { res = G4_UNSAT; goto done; }                  /* all branches dead */
            G4Frame *f = &fr[nfr - 1];
            while (g->tn > f->mark) g4_undo_last(g);
            g->qhead = f->mark;
            if (f->tried == 1) { f->tried = 2; g4_assign(g, f->var, 1); conflict = false; break; }   /* second branch x = 1 */
            nfr--;
        }
    }
done:
    return res;
}

/* Luby sequence 1,1,2,1,1,2,4,1,1,2,1,1,2,4,8,... (i >= 1): frequent short restarts, unbounded growth. */
static uint64_t g4_luby(uint64_t i) {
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
static G4Result g4_search(const Cnf *cnf, Rng *rng, uint64_t budget, uint64_t slice0, double grow,
                          bool *best, G4Stats *st) {
    G4 g; memset(&g, 0, sizeof g);
    memset(st, 0, sizeof *st);
    st->best_rogue = SIZE_MAX;
    bool empty = false;
    if (!g4_build(&g, cnf, rng, &empty)) { g4_free(&g); return G4_NOMEM; }
    if (empty) { g4_free(&g); return G4_UNSAT; }
    size_t nv = g.nv;
    uint32_t *perm = malloc((nv + 1) * sizeof *perm);
    G4Frame *fr = malloc((nv + 1) * sizeof *fr);
    if (!perm || !fr) { free(perm); free(fr); g4_free(&g); return G4_NOMEM; }

    G4Result res = G4_TIMEOUT;
    uint64_t spent = 0, slice = slice0 ? slice0 : budget;
    for (;;) {
        uint64_t left = budget > spent ? budget - spent : 0;
        res = g4_run(&g, rng, slice < left ? slice : left, perm, fr, best, st);
        spent += g.work;
        if (res == G4_SAT || res == G4_UNSAT || spent >= budget) break;
        st->restarts++;
        if (grow <= 0) slice = slice0 * g4_luby(st->restarts + 1);
        else { slice = (uint64_t)((double)slice * grow); if (slice < 1) slice = 1; }
    }
    st->work = spent;
    free(perm); free(fr); g4_free(&g);
    return res;
}

int solver_init_goc4(Solver *s, const SolverConfig *cfg) {
    const Cnf *cnf = solver_cnf(s);
    size_t nv = cnf->n_vars;
    if (nv == 0) { solver_set_assignment(s, NULL); return 1; }
    Rng rng = rng_new(cfg ? cfg->seed : 0);
    bool *best = calloc(nv, sizeof *best);
    if (!best) return -1;
    G4Stats st;
    G4Result r = g4_search(cnf, &rng, G4_BUDGET, G4_SLICE0, G4_GROW, best, &st);
    if (r == G4_NOMEM) { free(best); return -1; }
    if (r == G4_UNSAT) { free(best); return 0; }
    solver_set_assignment(s, best);          /* SAT: the model; Timeout: fewest rogues seen */
    free(best);
    return 1;
}
