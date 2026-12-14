/* Gold/Good Chain (goc.c) — see notes/goc.md.
 *
 * 1. sort all vars by popularity (occurrences, most first)
 * 2. enumerate 2^m value variants for the m most popular UNKNOWN vars
 * 3. for each variant: preset known + variant, run closure (unit prop + forced
 *    2-SAT) — the "plain knots" propagation step
 * 4. a variant that satisfies every clause -> SAT; otherwise its chain length is
 *    the number of vars the closure determined
 * 5. adopt the longest chain into `known`, goto 2 (regenerate variants for the
 *    new unknown set)
 *
 * Gold rule: the more vars are known, the less chance to fall into rogue
 * clauses from a wrong assumption.
 */
#include "sat.h"

#include <stdlib.h>
#include <string.h>

typedef struct { size_t v; size_t occ; } GocVar;

static int goc_cmp(const void *a, const void *b) {
    const GocVar *x = a, *y = b;
    if (x->occ != y->occ) return x->occ < y->occ ? 1 : -1; /* popularity desc */
    return x->v < y->v ? -1 : x->v > y->v;                /* tie by id */
}

/* Every clause has a determined true literal under val? */
static bool goc_all_sat(const Cnf *cnf, const int8_t *val) {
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

bool solver_init_goc2(Solver *s, const SolverConfig *cfg) {
    const Cnf *cnf = solver_cnf(s);
    size_t nv = cnf->n_vars;
    if (nv == 0) { solver_set_assignment(s, NULL); return true; }

    size_t m = cfg && cfg->goc_m ? cfg->goc_m : 4;
    if (m > 16) m = 16; /* shortcut: 2^m cap; raise for deeper chains */

    GocVar *vars = malloc(nv * sizeof *vars);
    size_t *order = malloc(nv * sizeof *order);
    int8_t *known = malloc(nv);
    int8_t *val = malloc(nv);
    int8_t *best = malloc(nv);
    bool *as = malloc(nv);
    if (!vars || !order || !known || !val || !best || !as) {
        free(vars); free(order); free(known); free(val); free(best); free(as);
        return false;
    }
    memset(known, -1, nv);

    bool result_sat = false;
    bool first_round = true;
    bool fallback_ready = false;
    size_t second_chain = 0;
    int8_t *fallback = malloc(nv); /* immutable snapshot of first-round runner-up */
    int8_t *runner_up = malloc(nv); /* scratch candidate for the current round */
    if (!fallback || !runner_up) {
        free(vars); free(order); free(known); free(val); free(best); free(as);
        free(fallback); free(runner_up);
        return false;
    }
    for (;;) {
        /* 1. popularity of the still-unknown vars */
        for (size_t v = 0; v < nv; v++) { vars[v].v = v; vars[v].occ = 0; }
        for (size_t ci = 0; ci < cnf->n_clauses; ci++) {
            const Lit *cl = cnf_clause(cnf, ci);
            size_t n = cnf_clause_len(cnf, ci);
            for (size_t k = 0; k < n; k++) vars[cl[k].var].occ++;
        }
        size_t nu = 0;
        for (size_t v = 0; v < nv; v++)
            if (known[v] < 0) order[nu++] = v;
        if (nu == 0) break;                       /* all known */
        qsort(vars, nv, sizeof *vars, goc_cmp);   /* full sort, unknowns float by occ */
        nu = 0;
        for (size_t i = 0; i < nv && nu < nv; i++)
            if (known[vars[i].v] < 0) order[nu++] = vars[i].v;

        size_t take = nu < m ? nu : m;            /* 2. m most popular unknown */
        size_t ncombo = (size_t)1 << take;
        size_t best_chain = 0;
        second_chain = 0;
        for (size_t combo = 0; combo < ncombo && !result_sat; combo++) {
            /* 3. preset known + variant, then closure */
            memcpy(val, known, nv);
            for (size_t i = 0; i < take; i++) val[order[i]] = (int8_t)((combo >> i) & 1u);
            int r = solver_2sat_closure(cnf, nv, val);
            if (r < 0) { free(vars); free(order); free(known); free(val); free(best); free(as); free(fallback); free(runner_up); return false; }
            if (r == 0) continue;                 /* dead variant */

            /* 4. SAT or chain length */
            if (goc_all_sat(cnf, val)) { memcpy(known, val, nv); result_sat = true; break; }
            size_t det = 0;
            for (size_t v = 0; v < nv; v++) det += val[v] >= 0;
            if (det > best_chain) {
                if (best_chain > second_chain) { second_chain = best_chain; memcpy(runner_up, best, nv); }
                best_chain = det; memcpy(best, val, nv);
            } else if (det > second_chain) {
                second_chain = det; memcpy(runner_up, val, nv);
            }
        }
        if (result_sat) break;
        if (best_chain == 0) {
            /* First try the best first-round chain. If its plain-GOC continuation
             * gets stuck, restart once from the second-longest first-round chain. */
            if (first_round && second_chain > 0) {
                /* No viable first-round extension: nothing to fall back from. */
                break;
            }
            if (fallback_ready) {
                memcpy(known, fallback, nv);
                fallback_ready = false;
                first_round = false;
                continue;
            }
            break;
        }
        /* Preserve the first round's runner-up before continuing with plain GOC. */
        if (first_round) {
            fallback_ready = second_chain > 0;
            if (fallback_ready) memcpy(fallback, runner_up, nv);
            first_round = false;
        }
        /* 5. adopt the longest chain, regenerate variants for the new unknowns */
        memcpy(known, best, nv);
    }

    for (size_t v = 0; v < nv; v++) as[v] = known[v] == 1;
    solver_set_assignment(s, as);
    free(vars); free(order); free(known); free(val); free(best); free(as); free(fallback); free(runner_up);
    return true;
}
