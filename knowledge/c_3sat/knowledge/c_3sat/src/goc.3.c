/* GOC.3 — see notes/goc.3.md.
 *
 * Diagnosis (tools/goc_trace.c): every plain-GOC failure on AIM originates in round 1.
 * The variant consistent with the real solution is among the round-1 candidates but is
 * not the longest chain, so "adopt the longest" commits to a wrong guess.
 *
 * Fix: round 1 enumerates the 2^m variants once, keeps EVERY non-dead chain, and tries
 * them longest-first. Each is continued with plain GOC (rounds 2+, unchanged) until one
 * ends SAT. If none does, the result degrades to exactly what plain GOC would return.
 */
#include "sat.h"

#include <stdlib.h>
#include <string.h>

typedef struct { size_t v; size_t occ; } GocVar;
typedef struct { size_t combo; size_t det; } Cand;

static int goc_cmp(const void *a, const void *b) {
    const GocVar *x = a, *y = b;
    if (x->occ != y->occ) return x->occ < y->occ ? 1 : -1;
    return x->v < y->v ? -1 : x->v > y->v;
}
static int cand_cmp(const void *a, const void *b) {   /* longest chain first, then combo id */
    const Cand *x = a, *y = b;
    if (x->det != y->det) return x->det < y->det ? 1 : -1;
    return x->combo < y->combo ? -1 : x->combo > y->combo;
}

static bool goc3_all_sat(const Cnf *cnf, const int8_t *val) {
    for (size_t ci = 0; ci < cnf->n_clauses; ci++) {
        const Lit *cl = cnf_clause(cnf, ci);
        size_t n = cnf_clause_len(cnf, ci);
        bool sat = false;
        for (size_t k = 0; k < n; k++)
            if (val[cl[k].var] >= 0 && (bool)val[cl[k].var] == cl[k].positive) { sat = true; break; }
        if (!sat) return false;
    }
    return true;
}

/* Unknown vars by popularity (desc). Returns how many unknowns. */
static size_t goc3_order(const Cnf *cnf, size_t nv, const int8_t *known, GocVar *vars, size_t *order) {
    for (size_t v = 0; v < nv; v++) { vars[v].v = v; vars[v].occ = 0; }
    for (size_t ci = 0; ci < cnf->n_clauses; ci++) {
        const Lit *cl = cnf_clause(cnf, ci);
        size_t n = cnf_clause_len(cnf, ci);
        for (size_t k = 0; k < n; k++) vars[cl[k].var].occ++;
    }
    qsort(vars, nv, sizeof *vars, goc_cmp);
    size_t nu = 0;
    for (size_t i = 0; i < nv; i++)
        if (known[vars[i].v] < 0) order[nu++] = vars[i].v;
    return nu;
}

/* Plain GOC rounds from `known` (in place). 1 = SAT (known is a full model), 0 = stuck, -1 = error. */
static int goc3_plain(const Cnf *cnf, size_t nv, size_t m, int8_t *known,
                      int8_t *val, int8_t *best, GocVar *vars, size_t *order) {
    for (;;) {
        size_t nu = goc3_order(cnf, nv, known, vars, order);
        if (nu == 0) return goc3_all_sat(cnf, known) ? 1 : 0;
        size_t take = nu < m ? nu : m, ncombo = (size_t)1 << take, best_chain = 0;
        for (size_t combo = 0; combo < ncombo; combo++) {
            memcpy(val, known, nv);
            for (size_t i = 0; i < take; i++) val[order[i]] = (int8_t)((combo >> i) & 1u);
            int r = solver_2sat_closure(cnf, nv, val);
            if (r < 0) return -1;
            if (r == 0) continue;
            if (goc3_all_sat(cnf, val)) { memcpy(known, val, nv); return 1; }
            size_t det = 0;
            for (size_t v = 0; v < nv; v++) det += val[v] >= 0;
            if (det > best_chain) { best_chain = det; memcpy(best, val, nv); }
        }
        if (best_chain == 0) return 0;
        memcpy(known, best, nv);
    }
}

bool solver_init_goc3(Solver *s, const SolverConfig *cfg) {
    const Cnf *cnf = solver_cnf(s);
    size_t nv = cnf->n_vars;
    if (nv == 0) { solver_set_assignment(s, NULL); return true; }

    size_t m = cfg && cfg->goc_m ? cfg->goc_m : 4;
    if (m > 16) m = 16;

    GocVar *vars = malloc(nv * sizeof *vars);
    size_t *order = malloc(nv * sizeof *order);
    size_t *order1 = malloc(nv * sizeof *order1);  /* round-1 order: goc3_plain clobbers `order` */
    int8_t *known = malloc(nv), *val = malloc(nv), *best = malloc(nv), *first = malloc(nv);
    bool *as = malloc(nv);
    Cand *cands = malloc(((size_t)1 << m) * sizeof *cands);
    bool ok = vars && order && order1 && known && val && best && first && as && cands;
    bool sat = false;

    if (ok) {
        memset(known, -1, nv);
        memcpy(first, known, nv);                 /* result if nothing is ever extended */
        size_t nu = goc3_order(cnf, nv, known, vars, order);
        memcpy(order1, order, nu * sizeof *order1);
        size_t take = nu < m ? nu : m, ncombo = (size_t)1 << take, nc = 0;

        /* round 1: keep every non-dead chain */
        for (size_t combo = 0; combo < ncombo && ok && !sat; combo++) {
            memset(val, -1, nv);
            for (size_t i = 0; i < take; i++) val[order1[i]] = (int8_t)((combo >> i) & 1u);
            int r = solver_2sat_closure(cnf, nv, val);
            if (r < 0) { ok = false; break; }
            if (r == 0) continue;
            if (goc3_all_sat(cnf, val)) { memcpy(known, val, nv); sat = true; break; }
            size_t det = 0;
            for (size_t v = 0; v < nv; v++) det += val[v] >= 0;
            cands[nc].combo = combo; cands[nc].det = det; nc++;
        }

        /* try candidates longest-first; each continued with plain GOC */
        if (ok && !sat) {
            qsort(cands, nc, sizeof *cands, cand_cmp);
            for (size_t c = 0; c < nc && ok && !sat; c++) {
                memset(val, -1, nv);
                for (size_t i = 0; i < take; i++) val[order1[i]] = (int8_t)((cands[c].combo >> i) & 1u);
                if (solver_2sat_closure(cnf, nv, val) <= 0) { ok = false; break; }
                memcpy(known, val, nv);
                int r = goc3_plain(cnf, nv, m, known, val, best, vars, order);
                if (r < 0) { ok = false; break; }
                if (r == 1) { sat = true; break; }
                if (c == 0) memcpy(first, known, nv);   /* == plain GOC's final state */
            }
            if (ok && !sat) memcpy(known, first, nv);   /* degrade to plain GOC output */
        }
    }
    if (ok) {
        for (size_t v = 0; v < nv; v++) as[v] = known[v] == 1;
        solver_set_assignment(s, as);
    }
    free(vars); free(order); free(order1); free(known); free(val); free(best); free(first); free(as); free(cands);
    return ok;
}
